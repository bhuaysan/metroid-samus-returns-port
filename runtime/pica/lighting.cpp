// The fragment lighting of a draw (lighting.h).
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers,
// https://www.3dbrew.org/wiki/GPU/Fragment_Lighting and gbatek "3DS GPU".
#include "lighting.h"

#include <math.h>
#include <string.h>

namespace pica {
namespace {

// The bits of a colour register the pages list: "0-7 unsigned, Blue", "10-17 unsigned, Green",
// "20-27 unsigned, Red" (GPUREG_LIGHTi_AMBIENT, GPUREG_LIGHTING_AMBIENT, 3dbrew; gbatek marks
// 8-9, 18-19, 28-29 "UNKNOWN (maybe Blue MSBs?)").
constexpr uint32_t kColourBits = 0x0FF3FCFF;

// A float1.5.10 value in bits 0-15 (GPUREG_LIGHTi_XY, _Z: "float1.5.10, X coordinate", 3dbrew;
// gbatek "Data Types": "floatX.Y.Z ... X sign bits, Y exponent bits, and Z mantissa bits") as a
// float: sign bit 15, exponent bits 10-14, mantissa bits 0-9. ASSUMPTION: the exponent is biased
// by 15 (IEEE binary16's), and exponent 0 is a zero of that sign, mantissa dropped (as f24()
// reads float24); flips if a light vector reads as other than a unit vector with it. Only a
// directional light's direction counts (lighting_setup()), and a bias common to the three
// components cancels in it. Exponent 31 is not read: lighting_check() stops at it.
float f16(uint32_t v) {
  const uint32_t e = v >> 10 & 0x1F;
  const float m = e == 0 ? 0.0f : ldexpf(1.0f + float(v & 0x3FF) / 1024.0f, int(e) - 15);
  return (v & 0x8000) != 0 ? -m : m;
}
bool f16_finite(uint32_t v) { return (v >> 10 & 0x1F) != 0x1F; }

// A float1.7.12 value in bits 0-19 (GPUREG_LIGHTi_ATTENUATION_BIAS, _SCALE: "float1.7.12,
// Distance attenuation bias", 3dbrew): sign bit 19, exponent bits 12-18, mantissa bits 0-11.
// gbatek: "(float24)/10h ;convert float1.7.16 to float1.7.12", so it is read as the float24
// with four more mantissa bits, with f24()'s bias and zero. Exponent 127 is not read:
// lighting_check() stops at it.
float f20(uint32_t v) { return f24(v << 4); }
bool f20_finite(uint32_t v) { return (v >> 12 & 0x7F) != 0x7F; }

// Light `id`'s distance attenuation is on: CONFIG1 bit 24 + id, "0 = enabled" (3dbrew).
bool attenuated(const Gpu& g, uint32_t id) { return (g.reg(0x1C4) >> (24 + id) & 1) == 0; }
// Whether one of light `id`'s four colours is not 0.
bool coloured(const Gpu& g, uint32_t id) {
  const uint32_t b = light_reg(id);
  return (g.reg(b) | g.reg(b + 1) | g.reg(b + 2) | g.reg(b + 3)) != 0;
}
// Lighting lookup table 16 + id, DAid ("10h-17h = DA0-7", GPUREG_LIGHTING_LUT_INDEX, gbatek).
constexpr uint32_t kDaTable = 16;

// Light `id`'s vector into `v`: LIGHTi_XY bits 0-15 X, 16-31 Y; LIGHTi_Z bits 0-15 Z.
void light_vector(const Gpu& g, uint32_t id, float v[3]) {
  const uint32_t b = light_reg(id);
  v[0] = f16(g.reg(b + 4) & 0xFFFF);
  v[1] = f16(g.reg(b + 4) >> 16);
  v[2] = f16(g.reg(b + 5) & 0xFFFF);
}

// Channel k (0 R, 1 G, 2 B) of a colour register: "0-7 Blue", "10-17 Green", "20-27 Red", n / 255.
float colour(uint32_t reg, uint32_t k) { return float(reg >> (20 - 10 * k) & 0xFF) / 255.0f; }

// Whether light `id` adds a specular term to the secondary colour, read where `secondary`: a
// SPECULAR0 or SPECULAR1 colour other than 0 (each multiplies its whole term, lighting_colours()).
bool adds_specular(const Gpu& g, uint32_t id, bool secondary) {
  return secondary && (g.reg(light_reg(id)) != 0 || g.reg(light_reg(id) + 1) != 0);
}

// Whether light `id` adds a term that needs the light itself per fragment: diffuse or specular,
// or the ambient colour of a positional light whose distance attenuation is on.
bool adds_colour_term(const Gpu& g, uint32_t id, bool primary, bool secondary) {
  const uint32_t b = light_reg(id);
  if (primary && g.reg(b + 2) != 0) return true;
  if (primary && g.reg(b + 3) != 0 && (g.reg(b + 9) & 1u) == 0 &&
      (g.reg(0x1C4) >> (24 + id) & 1) == 0)
    return true;
  return adds_specular(g, id, secondary);
}

// Whether the secondary colour uses the D0 table: "its enable bit in CONFIG1 (0x1C4) is 0: D0 bit
// 16" and "the light environment configuration (CONFIG0 bits 4-7) has that table", every one but
// 1 (3dbrew GPUREG_LIGHTING_CONFIG0's list of configurations). ASSUMPTION: otherwise D0 "reads as
// the constant 1.0 (before any scale)" with the scale not applied; flips if a 3DS frame shows
// the scale applied then.
bool d0_used(const Gpu& g) {
  return (g.reg(0x1C4) & 0x10000u) == 0 && (g.reg(0x1C3) >> 4 & 0xF) != 1;
}

// Whether the light environment configuration has the FR table: "1, 3, 5, 6 and 7 (value 8),
// not in 0, 2 and 4" (gbatek GPUREG_LIGHTING_CONFIG0's table).
bool fr_available(uint32_t env) {
  return env == 1 || env == 3 || env == 5 || env == 6 || env == 8;
}

// Whether a colour that is read gets its alpha from the FR table under Fresnel selector
// `fresnel`: bit 0 names the primary alpha, bit 1 the secondary ("1 = Primary alpha, 2 =
// Secondary alpha, 3 = Primary and secondary alpha", gbatek GPUREG_LIGHTING_CONFIG0).
bool fresnel_read(uint32_t fresnel, bool primary, bool secondary) {
  return (primary && (fresnel & 1u) != 0) || (secondary && (fresnel & 2u) != 0);
}

}  // namespace

bool lighting_on(const Gpu& g) { return g.reg(0x08F) == 1 && g.reg(0x1C6) == 0; }

// What stops, register by register (3dbrew "Fragment lighting registers"; gbatek the same):
//   0x1C2 NUM_LIGHTS: "0-2 Number of active lights - 1"; another bit.
//   0x1D9 LIGHT_PERMUTATION: "ID of the 1st ... 8th enabled light" in bits 4k..4k+2; for the
//         enabled lights, bit 4k+3, or one ID named twice (what a light counted twice does is on
//         no page).
//   0x1C3 CONFIG0: shadow (bit 0 "Shadow factor enabled", 16-19 the shadow attenuation's uses,
//         24-25 "Shadow map texture unit"); fresnel (2-3 "Fresnel selector"): selectors 1
//         ("Primary alpha"), 2 ("Secondary alpha") and 3 ("Primary and secondary alpha") are
//         implemented with exactly one light, when the FR table is on (CONFIG1 bit 19 clear;
//         otherwise they stop) and read 1.0 where the environment configuration has no FR table,
//         else scale x FR(input) (lighting_colours()); bits 28-29 "Bump mode" 2 (a tangent map:
//         not implemented) and 3
//         (on no page), mode 1 with bits 22-23 "Bump map texture unit" 3 (on no page); bits
//         8-11 other than "0x4", bit 31 other than "0x1", 4-7 "Light environment configuration"
//         other than the values listed (0-6, 8), and the unlisted bits 1, 12-15, 20-21, 26.
//         Bump mode 1, a normal map, is implemented (lighting_colours()). Under bump mode 0
//         ("Not used") bits 22-23 "Bump map texture unit" and 30 "Recalculate bump vectors" are
//         let through. ASSUMPTION: they configure nothing then; flips if a 3DS frame of a draw
//         without a bump map changes with them.
//   0x1C4 CONFIG1: for an enabled light, its shadow (bit id) or spot light (8 + id) enabled
//         ("0 = enabled, 1 = disabled"), unless it adds nothing (its four colours specular0,
//         specular1, diffuse, ambient are all 0 and no Fresnel input reads its vector for a
//         colour that is read; below); its distance attenuation (24 + id) enabled on a directional
//         light with a colour other than 0 (it has no position to measure a distance from; on no
//         page), or on lights whose attenuation tables (DA0-7) differ (below); a lookup table other than
//         D0 enabled (17 D1, 19 FR, 20 RB, 21 RG, 22 RR; D0, bit 16, below): D1 and the
//         reflection tables RB, RG, RR only where source 2 is read and an enabled light's
//         specular1 colour is not 0 (below); FR (bit 19 "Fresnel FR LUT disabled") stops when
//         enabled with Fresnel selector 0, and when disabled with another; bit 18 other than
//         "0x1"; bit 23 (unlisted).
//   Fresnel selector 1-3, whichever colours are read: more than one light stops ("Fresnel with
//   more than one light: not implemented"); LUTINPUT_SELECT (0x1D1) bits 12-14 other than 0-3
//   stops (4 "-L . P", the spot direction, and 5 "cos phi", the tangent's, not implemented; 6 and
//   7 on no page), and LUTINPUT_SCALE (0x1D2) bits 12-14 4 or 5 (on no page).
//   With source 2 read and the D0 table used (d0_used()): LUTINPUT_SELECT (0x1D1) bits 0-2 other
//   than 0-3 (4 "-L . P", the spot direction, and 5 "cos phi", the tangent's, are not
//   implemented; 6 and 7 are on no page), LUTINPUT_SCALE (0x1D2) bits 0-2 4 or 5 (on no page).
//   0x1C0 LIGHTING_AMBIENT, and of an enabled light LIGHTi_DIFFUSE and LIGHTi_AMBIENT, with
//         source 2 read also LIGHTi_SPECULAR0 and _SPECULAR1: a bit outside kColourBits.
//   LIGHTi_CONFIG (of an enabled light): bit 1 "Two side diffuse", any bit above 3 (unlisted).
//   Of an enabled light that adds a term to a colour the combiner reads (a diffuse colour not 0
//   with source 1 read, the ambient colour of an attenuated light likewise, a specular colour
//   not 0 with source 2 read, or a light vector a Fresnel input reads for a colour that is read:
//   source 1's alpha under selectors 1 and 3, source 2's under 2 and 3;
//   lighting_setup()): LIGHTi_XY or _Z with a component of exponent 31 (an infinity or NaN), or
//   LIGHTi_Z bits 16-31 (unlisted: 3dbrew lists 0-15); register 0x1D4 other than 1 (below). A
//   positional light (LIGHTi_CONFIG bit 0 = 0) is computed per fragment from the view vector
//   (lighting_colours(), with the ASSUMPTION there). Of an attenuated light that adds a colour
//   term: LIGHTi_ATTENUATION_BIAS or _SCALE with a bit above 19 (unlisted) or of exponent 127.
// The light type of a light that adds nothing (its four colours are all 0 and no Fresnel input
// reads its vector for a colour that is read) is let through: it decides only where the light vector
// points, which no part of that light's colour then reads. For the same reason its shadow, spot
// light and distance attenuation are let through (no term of that light is then scaled, and none
// is evaluated). Distance attenuation is let through for every light whose four colours are 0,
// one a Fresnel input reads included: the FR value is not a term of the light. ASSUMPTION:
// distance attenuation scales a light's diffuse, ambient and specular terms and not the Fresnel
// alpha; flips if a 3DS frame shows the alpha of an attenuated light changing with its distance.
//
// Distance attenuation: "The attenuation factor is DA(clip(bias + scale*distance, 0.0, 1.0))"
// (GPUREG_LIGHTi_ATTENUATION_BIAS, _SCALE, 3dbrew), DA the light's table, its input "[0.0, 1.0]
// ... unsigned 8bit number [0, 255]" (gbatek GPUREG_LIGHTING_LUT_DATA), with no abs or scale
// selector. The page gives no distance: ASSUMPTION: it is |P - X|, the length of the light
// vector before it is normalized (lighting_colours()); flips if a 3DS frame shows another
// falloff. ASSUMPTION: every light environment configuration has the DA tables (the pages'
// configuration table does not list them); flips if a 3DS frame shows an attenuated light
// unscaled in one. The program holds one table: lights whose tables differ stop. ASSUMPTION: shadow, spot light and distance attenuation only scale the light's
// own terms; flips if a 3DS frame shows a light with four colours 0 whose vector no Fresnel
// input reads for a colour that is read changing a pixel.
//
// The split of the two colours: ASSUMPTION: the primary colour is the global ambient plus each
// light's diffuse and ambient terms, with no specular term and no D0/D1/reflection LUT; the
// secondary colour is each light's specular0 x D0 plus specular1 x D1 x the reflection tables,
// with no ambient; flips if a 3DS frame shows otherwise. So D0 (CONFIG1 bit 16) may be on with
// only source 1 read; with source 2 read it is evaluated (lighting_colours()). D1 and the
// reflection tables RB, RG, RR stop when enabled unless source 2 is not read or every enabled
// light's specular1 is 0: off, each "reads as the constant 1.0" ("its value will always read a
// constant 1.0", CONFIG0, 3dbrew), so specular1 enters the secondary colour unscaled; with
// specular1 0, or source 2 not read, such a table is not evaluated and scales no term that
// reaches a colour (the ASSUMPTION here that it scales only specular1). Clamp highlights
// (CONFIG0 bit 27) and the geometric factors (LIGHTi_CONFIG bits 2-3) are let through; the
// pages name them and no more. ASSUMPTION: they act only on the secondary colour, as
// lighting_colours() has them; flips if a 3DS frame shows them in the primary colour.
//
// Register 0x1D4 is on no page with a name (gbatek lists it among the undocumented registers:
// "R/W=0FFFFF03h", "0-1 UNKNOWN", "8-31 UNKNOWN"). ASSUMPTION: 0x1D4 = 1 leaves the lighting as
// lighting_colours() computes it; flips if a 3DS frame of a lit draw shows otherwise. Another
// value stops at it.
uint32_t lighting_check(const Gpu& g, bool primary, bool secondary, const char** why) {
  static const char kUnlisted[] = "has a bit or value the pages do not list";
  const uint32_t num = g.reg(0x1C2);
  *why = kUnlisted;
  if ((num & ~7u) != 0) return 0x1C2;
  const uint32_t count = num + 1, perm = g.reg(0x1D9);
  uint32_t ids = 0;  // bit n: light n enabled
  for (uint32_t k = 0; k < count; ++k) {
    const uint32_t id = perm >> (4 * k) & 7;
    if ((perm >> (4 * k + 3) & 1) != 0) return 0x1D9;
    if ((ids >> id & 1) != 0) {
      *why = "names a light twice";
      return 0x1D9;
    }
    ids |= 1u << id;
  }
  const uint32_t c0 = g.reg(0x1C3);
  if ((c0 & 1u) != 0 || (c0 & 0x000F0000u) != 0 || (c0 & 0x03000000u) != 0) {
    *why = "enables shadow: not implemented";
    return 0x1C3;
  }
  const uint32_t fresnel = c0 >> 2 & 3;
  if (fresnel != 0 && count != 1) {
    *why = "Fresnel with more than one light: not implemented";
    return 0x1C2;
  }
  const uint32_t bump = c0 >> 28 & 3;
  if (bump == 2) {
    *why = "selects a tangent map: not implemented";
    return 0x1C3;
  }
  if (bump == 3 || (bump == 1 && (c0 >> 22 & 3) == 3)) return 0x1C3;
  const uint32_t env = c0 >> 4 & 0xF;
  if ((c0 >> 8 & 0xF) != 4 || (c0 >> 31) != 1 || (c0 & 0x0430F002u) != 0 || env == 7 || env > 8)
    return 0x1C3;
  const uint32_t c1 = g.reg(0x1C4);
  const uint32_t fr_sel = g.reg(0x1D1) >> 12 & 7;
  const bool fresnel_light = fresnel_read(fresnel, primary, secondary) &&
                             (c1 & 0x00080000u) == 0 && fr_available(env) &&
                             (fr_sel == 0 || fr_sel == 1 || fr_sel == 3);
  // Bit id: enabled light id adds a term (any of its four colours nonzero) or its vector is read
  // by a Fresnel input for a read colour's alpha (fresnel_light); a light with neither lets its
  // shadow and spot light through, scaling only 0.
  uint32_t affected = 0;
  bool any_specular1 = false;  // an enabled light's specular1 colour is not 0
  for (uint32_t id = 0; id < 8; ++id) {
    if ((ids >> id & 1) == 0) continue;
    const uint32_t b = light_reg(id);
    if (coloured(g, id) || fresnel_light) affected |= 1u << id;
    if (g.reg(b + 1) != 0) any_specular1 = true;
  }
  if ((c1 & affected) != affected) {
    *why = "enables a light's shadow: not implemented";
    return 0x1C4;
  }
  if ((c1 >> 8 & affected) != affected) {
    *why = "enables a spot light: not implemented";
    return 0x1C4;
  }
  for (uint32_t id = 0; id < 8; ++id)
    if ((ids >> id & 1) != 0 && attenuated(g, id) && coloured(g, id) &&
        (g.reg(light_reg(id) + 9) & 1u) != 0) {
      *why = "enables distance attenuation: not implemented";  // of a directional light
      return 0x1C4;
    }
  if (fresnel != 0) {
    if ((c1 & 0x00080000u) != 0) {
      *why = "selects fresnel with the FR table disabled: not implemented";
      return 0x1C4;
    }
  } else if ((c1 & 0x00080000u) == 0) {
    *why = "enables a lookup table: not implemented";
    return 0x1C4;
  }
  if ((c1 & 0x00720000u) != 0x00720000u && secondary && any_specular1) {
    *why = "enables a lookup table: not implemented";
    return 0x1C4;
  }
  if ((c1 & 0x00040000u) == 0 || (c1 & 0x00800000u) != 0) return 0x1C4;
  if (fresnel != 0) {
    const uint32_t scale = g.reg(0x1D2) >> 12 & 7;
    if (fr_sel == 4 || fr_sel == 5) {
      *why = "selects an FR input of the spot direction or the tangent: not implemented";
      return 0x1D1;
    }
    if (fr_sel > 5) return 0x1D1;
    if (scale == 4 || scale == 5) return 0x1D2;
  }
  if (secondary && d0_used(g)) {
    const uint32_t sel = g.reg(0x1D1) & 7, scale = g.reg(0x1D2) & 7;
    if (sel == 4 || sel == 5) {
      *why = "selects a D0 input of the spot direction or the tangent: not implemented";
      return 0x1D1;
    }
    if (sel > 5) return 0x1D1;
    if (scale == 4 || scale == 5) return 0x1D2;
  }
  if ((g.reg(0x1C0) & ~kColourBits) != 0) return 0x1C0;
  const uint32_t* da = nullptr;  // the attenuated lights' table
  for (uint32_t id = 0; id < 8; ++id) {
    if ((ids >> id & 1) == 0) continue;
    const uint32_t b = light_reg(id);
    const uint32_t diffuse = g.reg(b + 2);
    if ((diffuse & ~kColourBits) != 0) return b + 2;
    if ((g.reg(b + 3) & ~kColourBits) != 0) return b + 3;
    if (secondary && (g.reg(b) & ~kColourBits) != 0) return b;
    if (secondary && (g.reg(b + 1) & ~kColourBits) != 0) return b + 1;
    const uint32_t cfg = g.reg(b + 9);
    if ((cfg & 2u) != 0) {
      *why = "selects two-sided diffuse: not implemented";
      return b + 9;
    }
    if ((cfg & ~0xFu) != 0) return b + 9;
    const bool adds_colour = adds_colour_term(g, id, primary, secondary);
    if (!adds_colour && !fresnel_light) continue;
    if (adds_colour && attenuated(g, id)) {  // positional (above)
      for (uint32_t r = b + 10; r <= b + 11; ++r) {
        if ((g.reg(r) & ~0xFFFFFu) != 0) return r;
        if (!f20_finite(g.reg(r))) {
          *why = "is infinite or NaN";
          return r;
        }
      }
      const uint32_t* t = g.lighting_table(kDaTable + id);
      if (da != nullptr && memcmp(da, t, sizeof(uint32_t) * kLightEntries) != 0) {
        *why = "enables distance attenuation with tables that differ between lights: not "
               "implemented";
        return 0x1C4;
      }
      da = t;
    }
    const uint32_t xy = g.reg(b + 4), z = g.reg(b + 5);
    if ((z & ~0xFFFFu) != 0) return b + 5;
    if (!f16_finite(xy & 0xFFFF) || !f16_finite(xy >> 16)) {
      *why = "has an infinite or NaN component";
      return b + 4;
    }
    if (!f16_finite(z)) {
      *why = "has an infinite or NaN component";
      return b + 5;
    }
    if (g.reg(0x1D4) != 1) return 0x1D4;
  }
  *why = nullptr;
  return kNumRegs;
}

float lit_scale(uint32_t shape) {
  static const float kScale[8] = {1.0f, 2.0f, 4.0f, 8.0f, 0.0f, 0.0f, 0.25f, 0.5f};
  return kScale[shape >> kLitScaleShift & 7];
}

float lit_fr_scale(uint32_t shape) {
  static const float kScale[8] = {1.0f, 2.0f, 4.0f, 8.0f, 0.0f, 0.0f, 0.25f, 0.5f};
  return kScale[shape >> kLitFrScaleShift & 7];
}

// 3dbrew, GPUREG_LIGHTING_AMBIENT: "the initial value of the fragment primary color before the
// partial colors that correspond to each enabled light are added". A light's partial colour is
// its ambient colour plus its diffuse term (lighting_colours()); a light whose four colours are
// all 0 adds nothing to the RGB colours, though its vector can feed the FR term of a read
// colour's alpha. Of a light that adds a term, shadow and spot light are factors
// lighting_check() has made 1 (off), and distance attenuation is the one of its terms
// lighting_colours() scales. The sum
// saturates per channel at 1.0 once, after every light; the ambients' sum is clamped here and
// lighting_colours() clamps again after adding the diffuse terms, none negative: the result is
// the clamp of the whole sum. A colour's alpha is 1.0 where the fresnel selector does not name
// it. Each
// channel's value is n / 255 for the 8-bit n, as the combiner's other 8-bit colours
// (GPUREG_TEXENVi_COLOR, combiner_config()); lighting_check() stops at bits 8-9 of a channel,
// where the pages list only 0-7. ASSUMPTION: the primary and secondary sums clamp as described
// and an alpha is 1.0 without Fresnel; flips if a 3DS frame shows otherwise.
//
// The light vector L of a directional light: GPUREG_LIGHTi_XY, _Z "represent the light position
// (for a positional light) or the light direction vector (for a directional light)" (3dbrew);
// ASSUMPTION: the register vector is the light vector L, pointing from the surface towards the
// light, normalized before every use; flips if a 3DS frame shows the opposite direction. A vector
// of length 0 (each component +0 or -0, or of exponent 0, which f16() reads as a zero) has no
// direction: what the PICA200 does with it is unknown. It is taken as L^ = (0, 0, 0) here:
// lighting_colours() then gives d = 0 (no diffuse), H = V^, G = 0 and, with clamp highlights, no
// specular; the other lights are untouched. ASSUMPTION: a light vector of length 0 lights as
// L^ = 0 (no diffuse, H = V^); flips if a device or owner-checked picture shows otherwise.
//
// The D0 table is table 0 of the LUT port (pica.cpp's lighting_lut(); "0 D0") and FR is table 3
// ("3 FR", GPUREG_LIGHTING_LUT_INDEX, gbatek). The FR table's output is the alpha the selector
// names (fresnel_read()) with FR on when the environment configuration has FR (fr_available());
// where it has none, the table "will always read a constant 1.0" (gbatek
// GPUREG_LIGHTING_CONFIG0), so the alpha stays 1.0 unscaled. A positional light whose vector only
// a Fresnel input reads, and any positional light that adds a term, is stored as its f16 position
// (light[2k] x, y, z; w = 1.0, else w = 0.0 for a normalized direction).
uint32_t lighting_setup(const Gpu& g, bool primary, bool secondary, float ambient[4],
                        float light[2 * kMaxLights][4], float spec[2 * kMaxLights][4],
                        float lut[256], float fr_lut[256], float atten[2 * kMaxLights][4],
                        float da_lut[256]) {
  uint32_t sum[3];
  const uint32_t global = g.reg(0x1C0);
  for (uint32_t k = 0; k < 3; ++k) sum[k] = global >> (20 - 10 * k) & 0xFF;  // R, G, B
  const uint32_t count = (g.reg(0x1C2) & 7) + 1, perm = g.reg(0x1D9);
  memset(light, 0, sizeof(float) * 8 * kMaxLights);
  memset(spec, 0, sizeof(float) * 8 * kMaxLights);
  memset(atten, 0, sizeof(float) * 8 * kMaxLights);
  memset(da_lut, 0, 256 * sizeof(float));
  uint32_t used = 0, shape = (primary ? kLitPrimary : 0u) | (secondary ? kLitSecondary : 0u);
  const uint32_t c0 = g.reg(0x1C3), c1 = g.reg(0x1C4);
  const uint32_t env = c0 >> 4 & 0xF;
  const uint32_t selector = c0 >> 2 & 3;
  const bool fresnel = fresnel_read(selector, primary, secondary) && (c1 & 0x00080000u) == 0 &&
                       fr_available(env);
  const uint32_t fr_sel = g.reg(0x1D1) >> 12 & 7;
  const bool fr_needs_light = fresnel && (fr_sel == 0 || fr_sel == 1 || fr_sel == 3);
  if (fresnel) {
    if (fresnel_read(selector, primary, false)) shape |= kLitFresnel;
    if (fresnel_read(selector, false, secondary)) shape |= kLitFrSecondary;
    shape |= fr_sel << kLitFrSelShift |
             (g.reg(0x1D2) >> 12 & 7) << kLitFrScaleShift;
    if ((g.reg(0x1D0) & (1u << 13)) == 0) shape |= kLitFrAbs;
  }
  for (uint32_t n = 0; n < count; ++n) {
    const uint32_t id = perm >> (4 * n) & 7, b = light_reg(id);
    const uint32_t amb = g.reg(b + 3), diffuse = g.reg(b + 2), cfg = g.reg(b + 9);
    const bool adds_colour = adds_colour_term(g, id, primary, secondary);
    const bool positional = (cfg & 1u) == 0;
    const bool att = adds_colour && positional && attenuated(g, id);
    // An attenuated light's ambient colour is scaled per fragment.
    if (!(att && primary))
      for (uint32_t k = 0; k < 3; ++k) sum[k] += amb >> (20 - 10 * k) & 0xFF;
    if (!adds_colour && !fr_needs_light) continue;
    float v[3];
    light_vector(g, id, v);
    float* l = light[2 * used];
    float* d = light[2 * used + 1];
    if (positional) {
      for (uint32_t k = 0; k < 3; ++k) l[k] = v[k];
      l[3] = 1.0f;
      shape |= kLitPositional | (adds_colour ? uint32_t(kLitPoint) : 0u);
      if (att) {
        float* a = atten[2 * used];
        a[0] = f20(g.reg(b + 10)), a[1] = f20(g.reg(b + 11)), a[2] = 1.0f;
        if (primary)
          for (uint32_t k = 0; k < 3; ++k) atten[2 * used + 1][k] = colour(amb, k);
        const uint32_t* t = g.lighting_table(kDaTable + id);
        for (uint32_t i = 0; i < 256; ++i) da_lut[i] = float(t[i] & 0xFFFFFF);
      }
    } else {
      const float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
      for (uint32_t k = 0; k < 3; ++k) l[k] = len > 0 ? v[k] / len : 0.0f;
      l[3] = 0.0f;
    }
    for (uint32_t k = 0; k < 3; ++k) {
      d[k] = colour(diffuse, k);
      if (secondary) {
        spec[2 * used][k] = colour(g.reg(b), k);
        spec[2 * used + 1][k] = colour(g.reg(b + 1), k);
      }
    }
    d[3] = 1.0f;
    if (secondary) {
      // LIGHTi_CONFIG bits 2, 3: "Use geometric factor 0", "... 1" (3dbrew GPUREG_LIGHTi_CONFIG).
      // The page does not say what they scale; specular0 and specular1 are part of the
      // ASSUMPTION on the specular terms at lighting_colours().
      spec[2 * used][3] = (cfg & 4u) != 0 ? 1.0f : 0.0f;
      spec[2 * used + 1][3] = (cfg & 8u) != 0 ? 1.0f : 0.0f;
      if ((cfg & 0xCu) != 0) shape |= kLitGeometric;
    }
    ++used;
  }
  for (uint32_t k = 0; k < 3; ++k) ambient[k] = float(sum[k] < 0xFF ? sum[k] : 0xFF) / 255.0f;
  ambient[3] = 1.0f;
  memset(lut, 0, 256 * sizeof(float));
  if (secondary && d0_used(g)) {
    shape |= kLitD0 | (g.reg(0x1D1) & 7) << kLitSelShift | (g.reg(0x1D2) & 7) << kLitScaleShift;
    // GPUREG_LIGHTING_LUTINPUT_ABS bit 1: "abs() flag for the input of D0 (0=Enable, 1=Disable)"
    // (gbatek; "0 = abs on"). ASSUMPTION: 0x02222220 has bit 1 clear, so by the bit's meaning
    // D0's abs is on, and a table whose 256 entries form one curve in unsigned order (each delta
    // half the step to the next entry, entry 255's delta 0) uses unsigned indexing; flips if a
    // 3DS frame shows signed indexing.
    if ((g.reg(0x1D0) & 2u) == 0) shape |= kLitAbs;
    const uint32_t* t = g.lighting_table(0);
    for (uint32_t i = 0; i < 256; ++i) lut[i] = float(t[i] & 0xFFFFFF);
  }
  memset(fr_lut, 0, 256 * sizeof(float));
  if (fresnel) {
    // GPUREG_LIGHTING_LUTINPUT_ABS bit 13: "abs() flag for the input of FR (0=Enable, 1=Disable)"
    // (gbatek; the same rule as D0's bit 1 above).
    const uint32_t* t = g.lighting_table(3);
    for (uint32_t i = 0; i < 256; ++i) fr_lut[i] = float(t[i] & 0xFFFFFF);
  }
  // CONFIG0 bit 27 "Clamp highlights" (3dbrew); for the secondary colour alone by the ASSUMPTION
  // at lighting_check().
  if (secondary && (c0 & 0x08000000u) != 0) shape |= kLitClamp;
  // CONFIG0 bits 28-29 "Bump mode" 1, bits 22-23 "Bump map texture unit", bit 30 "Recalculate
  // bump vectors (0 = enabled)" (3dbrew). ASSUMPTION: the normal serves both colours; flips if a
  // 3DS frame shows the primary or the secondary colour without it.
  if ((c0 >> 28 & 3) == 1) {
    shape |= kLitBump | (c0 >> 22 & 3) << kLitBumpUnitShift;
    if ((c0 & 0x40000000u) == 0) shape |= kLitRenorm;
  }
  return shape;
}

// "Quaternions describe a transformation from surface-local space to eye space. In
// surface-local space, by definition (and up to permutation) the normal vector is (0,0,1)"
// (3dbrew GPU/Fragment Lighting). With q = (x, y, z, w), w the real part, the rotation q v q*
// takes (0, 0, 1) to (2(xz + yw), 2(yz - xw), z^2 + w^2 - x^2 - y^2) for a unit q. ASSUMPTION:
// the component order and the terms in w have the signs of q v q*; flips if a draw writes a
// quaternion with w other than 0 and a reference frame shows its lighting mirrored.
// The fragment's quaternion: each component is interpolated linearly with perspective
// correction, as colours and texture coordinates are (GL's interpolation of a varying), then
// normalized as a 4-vector. ASSUMPTION: there is no slerp or nlerp across the triangle, and the
// sign flip of a vertex quaternion with a negative dot product is not done; flips if a reference
// frame shows a lit triangle with a wrong band of light across it.
void lighting_normal(const float quat[4], float n[3]) {
  const float l = quat[0] * quat[0] + quat[1] * quat[1] + quat[2] * quat[2] + quat[3] * quat[3];
  const float r = l > 0 ? 1.0f / sqrtf(l) : 0.0f;
  const float x = quat[0] * r, y = quat[1] * r, z = quat[2] * r, w = quat[3] * r;
  n[0] = 2 * (x * z + y * w);
  n[1] = 2 * (y * z - x * w);
  n[2] = z * z + w * w - x * x - y * y;
}

// One table entry: with abs on, x below 0 becomes 0 (a one-sided light's "max(x, 0)";
// two-sided lights stop, lighting_check()), the entry floor(256 x) clamped to 0-255 and the
// fraction 256 x - entry; with abs off, the signed entry floor(128 x) clamped to -128..127, the
// fraction 128 x - entry, and the table read at the entry as an unsigned byte (entries 0-127 for
// [0, 1), 128-255 for [-1, 0)). The pages give the signed entry as "(int)(x/127.0f) & 0xFF"
// (GPUREG_LIGHTING_LUT_DATA, 3dbrew), which 128 x contradicts; ASSUMPTION: 128 x is taken here,
// the reading under which a signed table spans [-1, 1); flips if a 3DS frame shows the page's
// formula. The entry's word: bits 0-11 the value, bits 12-22 the delta's magnitude, bit 23 its
// sign (1 = negative), the result value + delta x fraction, neither clamped. ASSUMPTION: the
// scales are the pages' "fixed0.0.12" value (/ 4096) and "fixed1.0.11" delta (/ 2048) (3dbrew
// GPUREG_LIGHTING_LUT_DATA); flips if a 3DS frame shows another scale.
float lighting_lut_at(const float lut[256], bool abs, float x) {
  float entry, frac;
  uint32_t at;
  if (abs) {
    x = x > 0 ? x : 0;
    entry = floorf(256 * x);
    entry = entry < 0 ? 0 : entry > 255 ? 255 : entry;
    frac = 256 * x - entry;
    at = uint32_t(entry);
  } else {
    entry = floorf(128 * x);
    entry = entry < -128 ? -128 : entry > 127 ? 127 : entry;
    frac = 128 * x - entry;
    at = uint32_t(int32_t(entry)) & 0xFF;
  }
  const uint32_t w = uint32_t(lut[at]);
  const float delta = float(w >> 12 & 0x7FF) / 2048.0f;
  return float(w & 0xFFF) / 4096.0f + ((w >> 23 & 1) != 0 ? -delta : delta) * frac;
}

// A light's diffuse term: its diffuse colour times L . N ("the dot product of L and N determined
// the intensity of a lighting type called diffuse lighting", 3dbrew GPU/Fragment Lighting),
// 0 where that is below 0 (N facing away from the light) for a light with "Two
// side diffuse (0 = one side ...)" (GPUREG_LIGHTi_CONFIG; two-sided stops, lighting_check()).
//
// Its specular terms: ASSUMPTION: with d = max(L . N, 0) as above, V^ the view vector normalized
// ("normalized wherever V^ is used"; a zero one left zero), H = V^ + L not normalized and H^ =
// H / |H| (zero where H is): spec0 = D0 x specular0, times G = min(d / |H|^2, 1) (0 where
// |H|^2 = 0) when geometric factor 0 is on; spec1 = specular1, D1 and the reflection tables
// being off (1.0) or scaling a zero specular1 (lighting_check()), times G when geometric factor
// 1 is on; with clamp highlights, both 0 where d = 0. D0 = scale x the table at its input
// (0 N . H^, 1 V^ . H^, 2 N . V^, 3 L . N: LUTINPUT_SELECT "0h = N . H", "1h = V . H",
// "2h = N . V", "3h = L . N", gbatek), or 1.0 unscaled where the table is not used. The
// secondary colour is the clamp of the sum over the lights, "no ambient"; its alpha 1.0; flips
// if a 3DS frame shows otherwise.
//
// The alphas with a Fresnel selector other than 0: FR = scale x the FR table (table 3) at the input
// (the same 0-3 selectors, abs rule and lighting_lut_at() as D0, with LUTINPUT_ABS bit 13 and
// LUTINPUT_SCALE bits 12-14, gbatek), clamped to 0..1; where the environment configuration has
// no FR table it reads 1.0 (lighting_setup()). It is the primary alpha under selectors 1 and 3,
// the secondary under 2 and 3. With one light (lighting_check()), the FR input
// uses that light's L for N . H and L . N (and H for N . H / V . H), and the normal N as D0.
// A positional light (lighting_check()): 3dbrew GPU/Fragment Lighting gives V pointing from X into the camera and L from X to the light
// source, and 3dbrew GPU/Internal Registers gives LIGHTi_XY/_Z as the light position P for a
// positional light.
// ASSUMPTION: the view output is the unnormalized eye-space vector from X to the camera at the
// origin (so X = -view) and P is in the same eye space, hence L = P - X = P + view normalized
// before use; flips if a 3DS frame of a positional light shows otherwise.
//
// The normal with a normal map (bump mode 1): the texel's p = 2 c - 1 per channel (c the 8-bit
// channel / 255) is the surface-local normal, its z replaced by sqrt(max(0, 1 - p.x^2 - p.y^2))
// where kLitRenorm (CONFIG0 bit 30 clear), else used as sampled, not normalized; then rotated by
// the normalized quaternion, v' = q v q* = v + 2 u x (u x v + w v) with u = (x, y, z), which for
// v = (0, 0, 1) is lighting_normal()'s formula. The quaternion's own normal is not used then.
// ASSUMPTION: the bump normal is computed this way; flips if a 3DS frame shows otherwise.
void lighting_colours(uint32_t shape, const float ambient[4],
                      const float light[2 * kMaxLights][4], const float spec[2 * kMaxLights][4],
                      const float lut[256], const float fr_lut[256], const float quat[4],
                      const float view[3], const float bump[3], float primary[4],
                      float secondary[4], const float atten[2 * kMaxLights][4],
                      const float da_lut[256]) {
  float n[3];
  if ((shape & kLitBump) != 0) {
    float p[3] = {2 * bump[0] - 1, 2 * bump[1] - 1, 2 * bump[2] - 1};
    if ((shape & kLitRenorm) != 0) {
      const float zz = 1 - p[0] * p[0] - p[1] * p[1];
      p[2] = zz > 0 ? sqrtf(zz) : 0;
    }
    const float l = quat[0] * quat[0] + quat[1] * quat[1] + quat[2] * quat[2] + quat[3] * quat[3];
    const float r = l > 0 ? 1.0f / sqrtf(l) : 0.0f;
    const float u[3] = {quat[0] * r, quat[1] * r, quat[2] * r}, w = quat[3] * r;
    const float a[3] = {u[1] * p[2] - u[2] * p[1] + w * p[0], u[2] * p[0] - u[0] * p[2] + w * p[1],
                        u[0] * p[1] - u[1] * p[0] + w * p[2]};  // u x p + w p
    n[0] = p[0] + 2 * (u[1] * a[2] - u[2] * a[1]);
    n[1] = p[1] + 2 * (u[2] * a[0] - u[0] * a[2]);
    n[2] = p[2] + 2 * (u[0] * a[1] - u[1] * a[0]);
  } else {
    lighting_normal(quat, n);
  }
  float v[3] = {0, 0, 0};
  if (lit_needs_view(shape)) {
    const float vv = view[0] * view[0] + view[1] * view[1] + view[2] * view[2];
    const float r = vv > 0 ? 1.0f / sqrtf(vv) : 0.0f;
    for (uint32_t k = 0; k < 3; ++k) v[k] = view[k] * r;
  }
  auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  float c[3] = {ambient[0], ambient[1], ambient[2]}, s[3] = {0, 0, 0};
  const bool fresnel = lit_fresnel(shape);
  const uint32_t fr_sel = lit_fr_selector(shape);
  const bool second = (shape & kLitSecondary) != 0;
  const bool fr_h = fresnel && (fr_sel == 0 || fr_sel == 1);
  float fr_value = 1.0f;
  bool fr_done = false;
  for (uint32_t i = 0; i < kMaxLights && light[2 * i + 1][3] != 0; ++i) {
    const float* lp = light[2 * i];
    float l[3];
    float att = 1;
    if (lp[3] != 0) {  // positional: L = P + view = P - X (ASSUMPTION above)
      const float p[3] = {lp[0] + view[0], lp[1] + view[1], lp[2] + view[2]};
      const float pl = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
      if ((shape & kLitPoint) != 0 && atten[2 * i][2] != 0) {  // DA(clip(bias + scale x d))
        const float x = atten[2 * i][0] + atten[2 * i][1] * pl;
        att = lighting_lut_at(da_lut, true, x < 0 ? 0 : x > 1 ? 1 : x);
      }
      for (uint32_t k = 0; k < 3; ++k) l[k] = pl > 0 ? p[k] / pl : 0.0f;
    } else {
      for (uint32_t k = 0; k < 3; ++k) l[k] = lp[k];
    }
    const float ln = dot(l, n);
    const float d = ln > 0 ? ln : 0;
    for (uint32_t k = 0; k < 3; ++k) {
      const float amb = (shape & kLitPoint) != 0 ? atten[2 * i + 1][k] : 0;
      c[k] += (light[2 * i + 1][k] * d + amb) * att;
    }
    float h[3] = {}, hh = 0;
    if (second || fr_h) {
      for (uint32_t k = 0; k < 3; ++k) h[k] = v[k] + l[k];
      hh = dot(h, h);
    }
    const bool d0 = second && (shape & kLitD0) != 0;
    const bool d0_h = d0 && lit_selector(shape) < 2;
    float hn[3] = {};
    if (d0_h || fr_h) {
      const float r = hh > 0 ? 1.0f / sqrtf(hh) : 0.0f;
      for (uint32_t k = 0; k < 3; ++k) hn[k] = h[k] * r;
    }
    if (second) {
      float g = 0;
      if (hh > 0) g = d / hh < 1 ? d / hh : 1;
      float d0_value = 1;
      if (d0) {
        const uint32_t sel = lit_selector(shape);
        const float x = sel == 0 ? dot(n, hn) : sel == 1 ? dot(v, hn) : sel == 2 ? dot(n, v) : ln;
        d0_value = lit_scale(shape) * lighting_lut_at(lut, (shape & kLitAbs) != 0, x);
      }
      const float g0 = spec[2 * i][3] != 0 ? g : 1, g1 = spec[2 * i + 1][3] != 0 ? g : 1;
      const float ch = (shape & kLitClamp) != 0 && d == 0 ? 0.0f : 1.0f;
      for (uint32_t k = 0; k < 3; ++k)
        s[k] += (d0_value * spec[2 * i][k] * g0 + spec[2 * i + 1][k] * g1) * ch * att;
    }
    if (fresnel && fr_sel != 2 && !fr_done) {
      const float x = fr_sel == 0 ? dot(n, hn) : fr_sel == 1 ? dot(v, hn) : ln;
      fr_value = lit_fr_scale(shape) * lighting_lut_at(fr_lut, (shape & kLitFrAbs) != 0, x);
      fr_done = true;
    }
  }
  if (fresnel && fr_sel == 2) {
    const float x = dot(n, v);
    fr_value = lit_fr_scale(shape) * lighting_lut_at(fr_lut, (shape & kLitFrAbs) != 0, x);
  }
  for (uint32_t k = 0; k < 3; ++k) {
    primary[k] = c[k] < 1 ? c[k] : 1;
    secondary[k] = s[k] < 0 ? 0 : s[k] < 1 ? s[k] : 1;
  }
  // ASSUMPTION: an alpha the selector names is the FR value alone (clamp highlights and distance
  // attenuation do not touch it), the other stays 1.0; flips if a 3DS frame (or Azahar's colour
  // buffer) shows otherwise.
  const float fr = fr_value < 0 ? 0 : fr_value < 1 ? fr_value : 1;
  primary[3] = (shape & kLitFresnel) != 0 ? fr : 1.0f;
  secondary[3] = (shape & kLitFrSecondary) != 0 ? fr : 1.0f;
}

void lighting_fragment(const float ambient[4], const float light[2 * kMaxLights][4],
                       const float quat[4], float out[4]) {
  float spec[2 * kMaxLights][4] = {}, lut[256] = {}, fr_lut[256] = {}, none[4];
  const float view[3] = {0, 0, 0}, bump[3] = {0, 0, 0};
  lighting_colours(kLitPrimary, ambient, light, spec, lut, fr_lut, quat, view, bump, out, none);
}

}  // namespace pica
