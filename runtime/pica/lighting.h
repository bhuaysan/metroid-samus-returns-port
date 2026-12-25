// The fragment lighting of a draw: what of its registers runtime/pica implements, and the
// register to stop at for the rest. No GL here.
//
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers ("Fragment lighting registers":
// GPUREG_LIGHTi_*, GPUREG_LIGHTING_AMBIENT, _NUM_LIGHTS, _CONFIG0, _CONFIG1, _ENABLE1,
// _LIGHT_PERMUTATION; GPUREG_LIGHTING_ENABLE0), gbatek "3DS GPU" ("Fragment Lighting
// registers", the same tables).
#pragma once

#include <stdint.h>

#include "pica.h"

namespace pica {

// Lighting on: GPUREG_LIGHTING_ENABLE0 (0x08F) "1 = enabled" and GPUREG_LIGHTING_ENABLE1
// (0x1C6) "set to ... 0 when it is enabled", both exactly (3dbrew). Lighting off is 0 and 1
// (combiner.cpp); any other pair is neither.
bool lighting_on(const Gpu& gpu);

// The first light register of light `id` (0-7): SPECULAR0, SPECULAR1, DIFFUSE, AMBIENT follow
// from it, CONFIG is +9 (GPUREG_LIGHTi_* at 0x140 + 0x10 * i, 3dbrew and gbatek).
constexpr uint32_t light_reg(uint32_t id) { return 0x140 + 0x10 * id; }

// The lights a fragment's colours add a term for, at most kMaxLights (the permutation's eight):
// lighting_setup() fills `light[2k]` with light k's unit light vector (x, y, z, 0) and
// `light[2k + 1]` with its diffuse colour (R, G, B in 0..1, then 1.0, the mark of a light in
// use), in LIGHT_PERMUTATION's order, the lights that add nothing to a colour the combiner reads
// left out (a diffuse colour of 0 where only source 1 is read; also specular colours of 0 where
// source 2 is); after the last, `light[2k + 1][3]` is 0. In the GLSL `uniform vec4
// pica_light[16]` (combiner_glsl()). Where source 2 is read, `spec[2k]` holds the same light's
// SPECULAR0 colour (R, G, B, then 1.0 if its geometric factor 0 is on, else 0) and
// `spec[2k + 1]` its SPECULAR1 colour (the same with geometric factor 1): `uniform vec4
// pica_spec[16]`. A positional light's `light[2k]` holds its position and 1.0 in w instead of
// the unit vector. Where kLitPoint, `atten[2k]` holds light k's distance attenuation (bias,
// scale, 1.0 where it is on, else 0; 0) and `atten[2k + 1]` the ambient colour of an attenuated
// light (R, G, B; else 0), which is then not part of `ambient`: `uniform vec4 pica_atten[16]`;
// and `da_lut` the attenuation table the attenuated lights share.
constexpr uint32_t kMaxLights = 8;

// What of the lighting a draw's fragment shader computes (lighting_setup()'s result, part of the
// program's text; every value is a uniform): bit kLitPrimary, source 1 is read; kLitSecondary,
// source 2 is; kLitD0, the D0 table is used (else it reads 1.0), its input selector (0-3) in
// bits kLitSelShift, kLitAbs its abs flag on (unsigned indexing), its scale code in bits
// kLitScaleShift (0-3, 6, 7); kLitClamp, clamp highlights; kLitGeometric, some light's
// geometric factor is on; kLitBump, the normal from a normal map (bump mode 1) of the texture
// unit in bits kLitBumpUnitShift (0-2), kLitRenorm its z recomputed (CONFIG0 bit 30 clear);
// kLitFresnel, the primary alpha is the Fresnel table's value (source 1 is read and the Fresnel
// selector is 1 or 3; else it stays 1.0); kLitFrSecondary, the secondary alpha is (source 2 is
// read and the selector is 2 or 3); with either, the table's input selector (0-3) in bits
// kLitFrSelShift, kLitFrAbs its abs flag on (unsigned indexing), its scale code in bits
// kLitFrScaleShift (0-3, 6, 7); kLitPositional, some light whose vector is read is positional,
// so its light vector is computed from the fragment's view position (lighting_colours());
// kLitPoint, some light that adds a colour term is positional, so its terms can carry distance
// attenuation.
enum : uint32_t {
  kLitPrimary = 1u << 0,
  kLitSecondary = 1u << 1,
  kLitD0 = 1u << 2,
  kLitSelShift = 3,
  kLitAbs = 1u << 6,
  kLitScaleShift = 7,
  kLitClamp = 1u << 10,
  kLitGeometric = 1u << 11,
  kLitBump = 1u << 12,
  kLitBumpUnitShift = 13,
  kLitRenorm = 1u << 15,
  kLitFresnel = 1u << 16,
  kLitFrSelShift = 17,
  kLitFrAbs = 1u << 20,
  kLitFrScaleShift = 21,
  kLitPositional = 1u << 24,
  kLitPoint = 1u << 25,
  kLitFrSecondary = 1u << 26,
};
constexpr uint32_t lit_selector(uint32_t shape) { return shape >> kLitSelShift & 7; }
constexpr uint32_t lit_bump_unit(uint32_t shape) { return shape >> kLitBumpUnitShift & 3; }
constexpr uint32_t lit_fr_selector(uint32_t shape) { return shape >> kLitFrSelShift & 7; }
// The D0 table's output scale for the scale code of `shape` (GPUREG_LIGHTING_LUTINPUT_SCALE "0h
// = 1x, 1h = 2x, 2h = 4x, 3h = 8x, 6h = 0.25x, 7h = 0.5x", gbatek; 4 and 5 stop, lighting_check()).
float lit_scale(uint32_t shape);
// The same for the FR table's scale code in `shape` (GPUREG_LIGHTING_LUTINPUT_SCALE bits 12-14).
float lit_fr_scale(uint32_t shape);
// Whether the fragment shader of `shape` computes the Fresnel value, for either alpha.
constexpr bool lit_fresnel(uint32_t shape) {
  return (shape & (kLitFresnel | kLitFrSecondary)) != 0;
}
// Whether the fragment shader of `shape` reads the view vector (vertex output semantics
// 0x12-0x14): the D0 input N . H, V . H or N . V, a geometric factor (through H), a Fresnel
// input N . H, V . H or N . V, or a positional light.
constexpr bool lit_needs_view(uint32_t shape) {
  if ((shape & kLitPositional) != 0) return true;
  if ((shape & kLitSecondary) != 0 &&
      ((shape & kLitGeometric) != 0 || ((shape & kLitD0) != 0 && lit_selector(shape) < 3)))
    return true;
  return lit_fresnel(shape) && lit_fr_selector(shape) < 3;
}
// Whether the fragment shader of `shape` reads the quaternion (vertex output semantics
// 0x04-0x07): any Fresnel draw requires it, as the D0 path requires the quaternion for a light.
constexpr bool lit_needs_quat(uint32_t shape) { return lit_fresnel(shape); }

// Whether the lighting registers select only what runtime/pica implements of the fragment colours
// the combiner reads (`primary`: source 1; `secondary`: source 2): the primary colour as the
// global ambient colour plus, per enabled light, its ambient colour and its diffuse colour times
// the one-sided diffuse factor; the secondary colour as, per light, specular0 times D0 (or 1.0)
// plus specular1, each with its geometric factor when on, under clamp highlights when on; either
// alpha the Fresnel FR table under one light where the selector names it (or 1.0); a positional
// light's terms scaled by its distance attenuation when on; the normal from the quaternion, or
// from a normal map's texel rotated by it (lighting_colours()); nothing else that could change
// either enabled. Returns kNumRegs, else the register to stop at with `*why` its reason (a static
// string, put after the register's name in the STOP line), or nullptr for a bit or value the pages
// do not list. Called only for a draw with lighting on whose combiner reads source 1 or 2.
uint32_t lighting_check(const Gpu& gpu, bool primary, bool secondary, const char** why);

// The parts of the fragment colours of a draw lighting_check() let through that are the same for
// every fragment: into `ambient` R, G, B, A in 0..1, each of R, G, B the sum of
// LIGHTING_AMBIENT's and every enabled light's AMBIENT channel (8 bits each, 0xFF = 1.0),
// clamped to 1.0, A 1.0; into `light` and `spec` the lights (kMaxLights above); into `lut` the D0
// table's 256 entries, each its 24-bit word as a float (exact), where kLitD0; into `fr_lut` the
// FR table's (table 3) entries likewise, where lit_fresnel(); into `atten` and `da_lut` the
// distance attenuation (kMaxLights above). Returns the shape (kLitPrimary ...).
uint32_t lighting_setup(const Gpu& gpu, bool primary, bool secondary, float ambient[4],
                        float light[2 * kMaxLights][4], float spec[2 * kMaxLights][4],
                        float lut[256], float fr_lut[256], float atten[2 * kMaxLights][4],
                        float da_lut[256]);

// One fragment's colours from lighting_setup()'s results and the fragment's interpolated inputs:
// `quat` the quaternion (x, y, z, w as the vertex outputs carry it), `view` the view vector
// (read where lit_needs_view()), `bump` the bump unit's texel (R, G, B in 0..1; read where
// kLitBump). `primary`: the ambient plus each light's diffuse colour times
// max(L . N, 0), clamped to 1.0, A the Fresnel value where kLitFresnel, else 1.0; `secondary`
// (where kLitSecondary): the sum of each light's specular terms, clamped, A the Fresnel value
// where kLitFrSecondary, else 1.0. `atten` and
// `da_lut` are read where kLitPoint. The reference
// evaluator of combiner_glsl()'s lighting.
void lighting_colours(uint32_t shape, const float ambient[4],
                      const float light[2 * kMaxLights][4], const float spec[2 * kMaxLights][4],
                      const float lut[256], const float fr_lut[256], const float quat[4],
                      const float view[3], const float bump[3], float primary[4],
                      float secondary[4], const float atten[2 * kMaxLights][4] = nullptr,
                      const float da_lut[256] = nullptr);

// lighting_colours()'s primary colour alone.
void lighting_fragment(const float ambient[4], const float light[2 * kMaxLights][4],
                       const float quat[4], float out[4]);

// The normal of a quaternion (lighting_fragment(); the GLSL computes the same): `quat`
// normalized, then the image of the surface-local normal (0, 0, 1) under its rotation. A zero
// quaternion, which has no rotation, gives (0, 0, 0): every diffuse factor 0.
void lighting_normal(const float quat[4], float n[3]);

// One D0 table lookup (lighting_colours(); the GLSL computes the same): the entry for the input
// `x` (unsigned indexing where `abs`, else signed) from `lut` (lighting_setup()'s), its value plus
// its delta times the fraction of x past the entry.
float lighting_lut_at(const float lut[256], bool abs, float x);

}  // namespace pica
