// The fragment lighting's registers (runtime/pica/lighting.h) on values we wrote: with lighting
// on, a combiner that reads source 1 (the fragment primary colour) is let
// through only when lighting_check() finds each enabled light ambient, or with a
// diffuse colour, and nothing enabled that changes the colours read: the D0 table, D1/RB/RG/RR
// where source 2 is not read or every enabled light's specular1 is 0, and shadow, spot light or
// distance attenuation on a light whose four colours are 0 or on
// positional lights (scaling their terms; the last block); each other setting stops at its
// register with its reason. Let through, source 1's ambient part is the sum of the global and
// the enabled lights' ambient colours, clamped, alpha 1, and its lights the ones
// with a diffuse colour (lighting_setup()), in combiner_config()'s Combiner; per fragment, the
// normal from the quaternion (lighting_normal()) and the diffuse terms over the ambient part,
// clamped (lighting_fragment()), each term pinned by hand, and through combiner_run(). A read of
// source 2 (the secondary colour): what stops for it, the lights and the D0 table it hands on,
// one table lookup (lighting_lut_at()) and the secondary colour per fragment
// (lighting_colours()), by hand; the normal map's settings. Fresnel selector 1 with one light:
// what stops, the FR table and shape, the inputs it needs, its primary alpha per fragment and
// through combiner_run(). The base setup is a draw setup (two directional lights, ambient only,
// every lookup table off).
#include <math.h>

#include <initializer_list>

#include "combiner.h"
#include "lighting.h"
#include "pica_test.h"

namespace {

void set(pica::Gpu& g, uint32_t id, uint32_t value) {
  const uint32_t w[] = {value, hdr(id, 0xF, 0, false)};
  g.submit(w, 2);
}

constexpr uint32_t kConfig0 = 0x80000400;  // CONFIG0: "8-11 0x4", "31 0x1", nothing enabled
constexpr uint32_t kConfig1 = 0xFF7FFFFF;  // CONFIG1: every shadow, spot, table, attenuation off

// Lighting on, lights 2 and 5 enabled (NUM_LIGHTS 1, PERMUTATION 0x52), directional, one-sided,
// diffuse 0, ambient and specular0 set; stage 0 RGB Modulate(source 1, texture 0), alpha
// Modulate(primary, texture 0); stages 1-5 pass it on.
void base(pica::Gpu& g) {
  set(g, 0x080, 0x7);  // units 0-2 on, so that texture 0 reads its texel
  set(g, 0x08F, 1);
  set(g, 0x1C6, 0);
  set(g, 0x1C0, 0x01004010);
  set(g, 0x1C2, 1);
  set(g, 0x1D9, 0x52);
  set(g, 0x1C3, kConfig0);
  set(g, 0x1C4, kConfig1);
  for (uint32_t id = 0; id < 8; ++id) {
    set(g, pica::light_reg(id), 0x0FF3FCFF);       // specular0 white
    set(g, pica::light_reg(id) + 3, 0x05A2208D);   // ambient
    set(g, pica::light_reg(id) + 9, 1);            // directional
    set(g, pica::light_reg(id) + 5, 0x3C00);       // towards (0, 0, 1): float1.5.10 1.0 in Z
  }
  set(g, 0x1D4, 1);
  const uint32_t stage0[5] = {0x0E300E31, 0, 0x00010001, 0, 0};
  for (uint32_t k = 0; k < 5; ++k) set(g, 0x0C0 + k, stage0[k]);
  for (uint32_t i = 1; i < 6; ++i) set(g, pica::texenv_reg(i), 0x0FFF0FFF);
}

// combiner_config()'s result for the base with one register changed (reg 0: none), its reason.
uint32_t judge(uint32_t reg, uint32_t value, const char** why) {
  pica::Gpu g;
  base(g);
  if (reg != 0) set(g, reg, value);
  CHECK(g.status().stop == pica::Stop::kNone);
  pica::Combiner c;
  const uint32_t got = pica::combiner_config(g, &c);
  *why = c.stop_why;
  return got;
}

}  // namespace

int main() {
  static const char kUnlisted[] = "has a bit or value the pages do not list";
  static const char kShadow[] = "enables shadow: not implemented";
  static const char kTangent[] = "selects a tangent map: not implemented";
  static const char kLightShadow[] = "enables a light's shadow: not implemented";
  static const char kSpot[] = "enables a spot light: not implemented";
  static const char kAtten[] = "enables distance attenuation: not implemented";
  static const char kLut[] = "enables a lookup table: not implemented";
  static const char kInf[] = "has an infinite or NaN component";
  static const char kTwoSided[] = "selects two-sided diffuse: not implemented";
  static const char kTwice[] = "names a light twice";
  static const char* const kPrimary = nullptr;  // let through: no stop, no reason
  const uint32_t kL5 = pica::light_reg(5), kL2 = pica::light_reg(2), kL3 = pica::light_reg(3);
  const struct {
    uint32_t reg, value, want;  // want: the register stopped at
    const char* why;
  } cases[] = {
      {0, 0, pica::kNumRegs, kPrimary},                   // the base: let through
      {0x1C2, 0x9, 0x1C2, kUnlisted},                     // NUM_LIGHTS bit 3
      {0x1D9, 0x5A, 0x1D9, kUnlisted},                    // the 1st ID's bit 3
      {0x1D9, 0xD2, 0x1D9, kUnlisted},                    // the 2nd ID's bit 3
      {0x1D9, 0x852, pica::kNumRegs, kPrimary},           // a 3rd field, unused: not read
      {0x1D9, 0x22, 0x1D9, kTwice},                       // light 2 twice
      {0x1C3, kConfig0 | 1, 0x1C3, kShadow},              // shadow factor
      {0x1C3, kConfig0 | 1u << 16, 0x1C3, kShadow},       // shadow on the primary colour
      {0x1C3, kConfig0 | 1u << 19, 0x1C3, kShadow},       // shadow on the alpha
      {0x1C3, kConfig0 | 1u << 24, 0x1C3, kShadow},       // shadow map unit 1
      // Fresnel selectors 2 and 3 with the base's three lights: more than one light.
      {0x1C3, kConfig0 | 2u << 2, 0x1C2, "Fresnel with more than one light: not implemented"},
      {0x1C3, kConfig0 | 3u << 2, 0x1C2, "Fresnel with more than one light: not implemented"},
      {0x1C3, kConfig0 | 1u << 28, pica::kNumRegs, kPrimary},  // bump mode 1, unit 0
      {0x1C3, kConfig0 | 5u << 28 | 2u << 22, pica::kNumRegs, kPrimary},  // unit 2, bit 30
      {0x1C3, kConfig0 | 1u << 28 | 3u << 22, 0x1C3, kUnlisted},  // bump map unit 3
      {0x1C3, kConfig0 | 2u << 28, 0x1C3, kTangent},       // bump mode 2
      {0x1C3, kConfig0 | 3u << 28, 0x1C3, kUnlisted},      // bump mode 3
      {0x1C3, kConfig0 | 3u << 22, pica::kNumRegs, kPrimary},  // unit bits under mode 0
      {0x1C3, kConfig0 | 1u << 30, pica::kNumRegs, kPrimary},  // bit 30 under mode 0
      {0x1C3, kConfig0 | 1u << 27, pica::kNumRegs, kPrimary},  // clamp highlights: source 2
      {0x1C3, 0x80000500, 0x1C3, kUnlisted},              // bits 8-11 not 0x4
      {0x1C3, 0x00000400, 0x1C3, kUnlisted},              // bit 31 not 0x1
      {0x1C3, kConfig0 | 2, 0x1C3, kUnlisted},            // bit 1
      {0x1C3, kConfig0 | 1u << 12, 0x1C3, kUnlisted},    // bit 12
      {0x1C3, kConfig0 | 0xFu << 12, 0x1C3, kUnlisted},   // bits 12-15
      {0x1C3, kConfig0 | 1u << 20, 0x1C3, kUnlisted},     // bit 20
      {0x1C3, kConfig0 | 1u << 26, 0x1C3, kUnlisted},     // bit 26
      {0x1C3, kConfig0 | 7u << 4, 0x1C3, kUnlisted},      // configuration value 7
      {0x1C3, kConfig0 | 9u << 4, 0x1C3, kUnlisted},      // configuration value 9
      {0x1C3, kConfig0 | 8u << 4, pica::kNumRegs, kPrimary},  // "8 Configuration 7"
      {0x1C3, kConfig0 | 6u << 4, pica::kNumRegs, kPrimary},  // configuration 6
      {0x1C4, kConfig1 & ~(1u << 5), 0x1C4, kLightShadow},    // light 5's shadow
      {0x1C4, kConfig1 & ~(1u << 3), pica::kNumRegs, kPrimary},  // light 3's: not enabled
      {0x1C4, kConfig1 & ~(1u << 10), 0x1C4, kSpot},           // light 2's spot light
      {0x1C4, kConfig1 & ~(1u << 29), 0x1C4, kAtten},          // light 5's attenuation
      {0x1C4, kConfig1 & ~(1u << 16), pica::kNumRegs, kPrimary},  // D0: specular only
      {0x1C4, kConfig1 & ~(1u << 17), pica::kNumRegs, kPrimary},  // D1: specular1 0
      {0x1C4, kConfig1 & ~(1u << 19), 0x1C4, kLut},            // FR
      {0x1C4, kConfig1 & ~(1u << 20), pica::kNumRegs, kPrimary},  // RB: specular1 0
      {0x1C4, kConfig1 & ~(1u << 21), pica::kNumRegs, kPrimary},  // RG: specular1 0
      {0x1C4, kConfig1 & ~(1u << 22), pica::kNumRegs, kPrimary},  // RR: specular1 0
      {0x1C4, kConfig1 & ~(1u << 18), 0x1C4, kUnlisted},       // bit 18 not "0x1"
      {0x1C4, kConfig1 | 1u << 23, 0x1C4, kUnlisted},          // bit 23
      {0x1C0, 0x01004010 | 1u << 8, 0x1C0, kUnlisted},         // LIGHTING_AMBIENT bit 8
      {0x1C0, 0x01004010 | 1u << 30, 0x1C0, kUnlisted},        // bit 30
      {kL5 + 2, 1, pica::kNumRegs, kPrimary},                   // light 5's diffuse
      {kL2 + 2, 1u << 20, pica::kNumRegs, kPrimary},            // light 2's diffuse red
      {kL5 + 2, 1u << 18, kL5 + 2, kUnlisted},                  // light 5's diffuse bit 18
      {kL5 + 5, 0, pica::kNumRegs, kPrimary},                   // no direction, diffuse 0
      {kL3 + 2, 0x0FF3FCFF, pica::kNumRegs, kPrimary},          // light 3's: not enabled
      {kL5 + 3, 0x05A2208D | 1u << 9, kL5 + 3, kUnlisted},      // light 5's ambient bit 9
      {kL2 + 9, 3, kL2 + 9, kTwoSided},                          // two-sided diffuse
      {kL2 + 9, 5, pica::kNumRegs, kPrimary},                    // geometric factor 0
      {kL5 + 9, 9, pica::kNumRegs, kPrimary},                    // geometric factor 1: source 2
      {kL5 + 9, 0x11, kL5 + 9, kUnlisted},                       // bit 4
      {kL5 + 9, 0, pica::kNumRegs, kPrimary},                    // positional: let through
      // Each unlisted bit by itself, and the colour registers' upper unlisted bits (gbatek
      // "20-21 UNKNOWN"; 3dbrew lists Red at 20-27 only).
      {0x1C3, kConfig0 | 1u << 21, 0x1C3, kUnlisted},            // CONFIG0 bit 21
      {0x1C0, 0x01004010 | 1u << 28, 0x1C0, kUnlisted},          // LIGHTING_AMBIENT bit 28
      {0x1C0, 0x01004010 | 1u << 29, 0x1C0, kUnlisted},          // bit 29
      {kL2 + 3, 0x05A2208D | 1u << 28, kL2 + 3, kUnlisted},      // light 2's ambient bit 28
  };
  for (uint32_t n = 0; n < sizeof cases / sizeof *cases; ++n) {
    const char* why = nullptr;
    const uint32_t got = judge(cases[n].reg, cases[n].value, &why);
    const bool ok = got == cases[n].want &&
                    (cases[n].why == nullptr ? why == nullptr
                                             : why != nullptr && strcmp(why, cases[n].why) == 0);
    if (!ok) printf("case %u: 0x%03X %s\n", n, got, why ? why : "-");
    CHECK(ok);
  }
  auto near = [](float got, float want) {
    if (fabsf(got - want) <= 1e-6f) return true;
    printf("got %.7f want %.7f\n", got, want);
    return false;
  };
  auto vec = [&near](const float* got, float x, float y, float z) {
    return near(got[0], x) && near(got[1], y) && near(got[2], z);
  };
  // Source 2 with lighting on (stage 0 RGB Modulate(source 2, texture 0)), D0 on: what stops
  // for it, one register changed per case; with source 1 alone the same values pass.
  {
    static const char kD0Input[] =
        "selects a D0 input of the spot direction or the tangent: not implemented";
    const struct {
      uint32_t reg, value, want, want1;  // want: with source 2; want1: with source 1 alone
      const char* why;
    } spec[] = {
        {0, 0, pica::kNumRegs, pica::kNumRegs, kPrimary},
        {0x1D1, 1, pica::kNumRegs, pica::kNumRegs, kPrimary},        // V . H
        {0x1D1, 3, pica::kNumRegs, pica::kNumRegs, kPrimary},        // L . N
        {0x1D1, 4, 0x1D1, pica::kNumRegs, kD0Input},                 // -L . P
        {0x1D1, 5, 0x1D1, pica::kNumRegs, kD0Input},                 // cos phi
        {0x1D1, 6, 0x1D1, pica::kNumRegs, kUnlisted},
        {0x1D1, 7, 0x1D1, pica::kNumRegs, kUnlisted},
        {0x1D1, 0x77777770, pica::kNumRegs, pica::kNumRegs, kPrimary},  // the unused tables'
        {0x1D2, 4, 0x1D2, pica::kNumRegs, kUnlisted},                // scale code 4
        {0x1D2, 5, 0x1D2, pica::kNumRegs, kUnlisted},
        {0x1D2, 7, pica::kNumRegs, pica::kNumRegs, kPrimary},        // 0.5x
        {0x1D2, 0x55555550, pica::kNumRegs, pica::kNumRegs, kPrimary},
        {kL5, 0x0FF3FCFF | 1u << 8, kL5, pica::kNumRegs, kUnlisted},  // SPECULAR0 bit 8
        {kL2 + 1, 1u << 28, kL2 + 1, pica::kNumRegs, kUnlisted},      // SPECULAR1 bit 28
        {kL3, 1u << 8, pica::kNumRegs, pica::kNumRegs, kPrimary},     // light 3: not enabled
        {kL5 + 9, 0, pica::kNumRegs, pica::kNumRegs, kPrimary},     // positional
        {kL5 + 5, 0, pica::kNumRegs, pica::kNumRegs, kPrimary},      // no direction: L^ = 0
        {kL5 + 9, 3, kL5 + 9, kL5 + 9, kTwoSided},
        {0x1D4, 0, 0x1D4, pica::kNumRegs, kUnlisted},
        {0x1C4, kConfig1 & ~(1u << 17), pica::kNumRegs, pica::kNumRegs, kPrimary},  // D1: specular1 0
    };
    for (uint32_t pass = 0; pass < 2; ++pass)
      for (uint32_t n = 0; n < sizeof spec / sizeof *spec; ++n) {
        pica::Gpu g;
        base(g);
        set(g, 0x1C4, kConfig1 & ~(1u << 16));
        set(g, 0x1D1, 2);
        set(g, 0x0C0, pass == 0 ? 0x0E300E32u : 0x0E300E31u);
        if (spec[n].reg != 0) set(g, spec[n].reg, spec[n].value);
        pica::Combiner c;
        const uint32_t got = pica::combiner_config(g, &c);
        const uint32_t want = pass == 0 ? spec[n].want : spec[n].want1;
        const char* why = want == pica::kNumRegs ? nullptr : spec[n].why;
        const bool ok = got == want && (why == nullptr ? c.stop_why == nullptr
                                                       : c.stop_why != nullptr &&
                                                             strcmp(c.stop_why, why) == 0);
        if (!ok) printf("source %u case %u: 0x%03X %s\n", 2 - pass, n, got,
                        c.stop_why ? c.stop_why : "-");
        CHECK(ok);
      }
    // With D0 not used (off in CONFIG1, or configuration 1, which has none) its input and scale
    // are not read.
    const uint32_t off[2][2] = {{0x1C4, kConfig1}, {0x1C3, kConfig0 | 1u << 4}};
    for (const auto& o : off) {
      pica::Gpu g;
      base(g);
      set(g, 0x1C4, kConfig1 & ~(1u << 16));
      set(g, 0x0C0, 0x0E300E32);
      set(g, 0x1D1, 7);
      set(g, 0x1D2, 4);
      set(g, o[0], o[1]);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit &&
            (c.lit_shape & pica::kLitD0) == 0);
    }
    // In stage 2's alpha, after a stage 0 that reads no source 1: let through too.
    pica::Gpu h;
    base(h);
    set(h, 0x0C0, 0x0E300E33);
    set(h, 0x0D0, 0x0FF20FFF);
    pica::Combiner c;
    CHECK(pica::combiner_config(h, &c) == pica::kNumRegs && c.lit &&
          c.lit_shape == pica::kLitSecondary && (c.sources >> pica::kSrcFragSecondary & 1));
  }
  // D1, RB, RG and RR (CONFIG1 bits 17, 20-22): each scales only specular1 (lighting.cpp's
  // assumption), so it stops only where source 2 is read and an enabled light's specular1 is
  // not 0; with a 0 specular1 or no source 2 read it cannot change a colour. FR (bit 19) with
  // selector 0 still stops; selector 1 is tested below.
  for (const uint32_t bit : {17u, 20u, 21u, 22u}) {
    const struct {
      uint32_t stage, specular1, want;
    } cases[] = {
        {0x0E300E32, 0, pica::kNumRegs},           // source 2 read, specular1 0
        {0x0E300E32, 0x01004010, 0x1C4},           // source 2 read, specular1 on
        {0x0E300E31, 0x01004010, pica::kNumRegs},  // source 1 only, specular1 on
    };
    for (const auto& t : cases) {
      pica::Gpu g;
      base(g);
      set(g, 0x0C0, t.stage);
      set(g, 0x1C4, kConfig1 & ~(1u << bit));
      if (t.specular1 != 0) set(g, kL2 + 1, t.specular1);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      const bool ok = got == t.want &&
                      (t.want == pica::kNumRegs
                           ? c.stop_why == nullptr
                           : c.stop_why != nullptr && strcmp(c.stop_why, kLut) == 0);
      if (!ok)
        printf("table bit %u stage 0x%08X specular1 0x%08X: 0x%03X %s\n", bit, t.stage,
               t.specular1, got, c.stop_why ? c.stop_why : "-");
      CHECK(ok);
    }
  }
  // All four together on a disabled light's specular1: the enabled lights' specular1 is 0, so
  // the tables are not read.
  {
    pica::Gpu g;
    base(g);
    set(g, 0x0C0, 0x0E300E32);
    set(g, 0x1C4, kConfig1 & ~0x00720000u);
    set(g, kL3 + 1, 0x01004010);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.stop_why == nullptr);
  }
  // What source 2 hands on (lighting_setup()): the shape, the lights with a specular colour in
  // the permutation's order with their specular0 and specular1 colours and geometric factor
  // flags, the D0 table as written. Lights 2 and 5 (base): light 2 specular0 0x80, 0x40, 0x20,
  // specular1 0, geometric factor 0; light 5 specular0 0, specular1 B 0x10, geometric factor 1.
  {
    pica::Gpu g;
    base(g);
    set(g, 0x0C0, 0x0E300E32);
    set(g, 0x1C4, kConfig1 & ~(1u << 16));
    set(g, 0x1C3, kConfig0 | 1u << 27);
    set(g, 0x1D0, 0x02222220);
    set(g, 0x1D1, 0x77777771);
    set(g, 0x1D2, 0x55555557);
    set(g, kL2, 0x08010020);
    set(g, kL2 + 9, 5);
    set(g, kL5, 0);
    set(g, kL5 + 1, 0x10);
    set(g, kL5 + 9, 9);
    set(g, kL5 + 4, 0x3C000000);  // light 5 towards (0, 1, 0)
    set(g, kL5 + 5, 0);
    set(g, 0x1C5, 0x0005);  // table 0, entry 5: 0xABCDEF there, 0x123456 at 6
    set(g, 0x1C8, 0xABCDEF);
    set(g, 0x1CF, 0x123456);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    CHECK(c.lit_shape == (pica::kLitSecondary | pica::kLitD0 | 1u << pica::kLitSelShift |
                          pica::kLitAbs | 7u << pica::kLitScaleShift | pica::kLitClamp |
                          pica::kLitGeometric));
    CHECK(pica::lit_selector(c.lit_shape) == 1 && pica::lit_scale(c.lit_shape) == 0.5f &&
          pica::lit_needs_view(c.lit_shape));
    CHECK(vec(c.lit_light[0], 0, 0, 1) && c.lit_light[1][3] == 1);
    CHECK(vec(c.lit_spec[0], 0x80 / 255.0f, 0x40 / 255.0f, 0x20 / 255.0f) &&
          c.lit_spec[0][3] == 1);
    CHECK(vec(c.lit_spec[1], 0, 0, 0) && c.lit_spec[1][3] == 0);
    CHECK(vec(c.lit_light[2], 0, 1, 0) && c.lit_light[3][3] == 1);
    CHECK(vec(c.lit_spec[2], 0, 0, 0) && c.lit_spec[2][3] == 0);
    CHECK(vec(c.lit_spec[3], 0, 0, 0x10 / 255.0f) && c.lit_spec[3][3] == 1);
    CHECK(c.lit_light[5][3] == 0);
    CHECK(c.lit_lut[5] == float(0xABCDEF) && c.lit_lut[6] == float(0x123456) &&
          c.lit_lut[4] == 0 && c.lit_lut[7] == 0);
    // LUTINPUT_ABS bit 1 set: abs off. A light with no specular colour is left out (light 2's
    // 0 now: light 5 first). The scale code 2 (4x).
    set(g, 0x1D0, 0x02222222);
    set(g, 0x1D2, 2);
    set(g, kL2, 0);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    CHECK((c.lit_shape & pica::kLitAbs) == 0 && pica::lit_scale(c.lit_shape) == 4.0f);
    CHECK(vec(c.lit_light[0], 0, 1, 0) && c.lit_light[3][3] == 0);
    // N . V (2) and L . N (3) need no H: without a geometric factor, L . N needs no view.
    set(g, kL5 + 9, 1);
    set(g, 0x1D1, 3);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && !pica::lit_needs_view(c.lit_shape));
    set(g, 0x1D1, 2);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && pica::lit_needs_view(c.lit_shape));
  }
  // The normal map in the shape (lighting_setup()) and its unit among the sources read
  // (combiner_config()): mode 1, unit 1, bit 30 clear (z recomputed) or set; under mode 0 none.
  {
    const struct {
      uint32_t config0, shape, unit_bit;
    } maps[] = {
        {kConfig0 | 1u << 28 | 1u << 22, pica::kLitBump | 1u << pica::kLitBumpUnitShift |
                                             pica::kLitRenorm, 1u << pica::kSrcTexture1},
        {kConfig0 | 5u << 28 | 2u << 22, pica::kLitBump | 2u << pica::kLitBumpUnitShift,
         1u << pica::kSrcTexture2},
        {kConfig0 | 4u << 28 | 3u << 22, 0, 0},
    };
    for (const auto& m : maps) {
      pica::Gpu g;
      base(g);
      set(g, 0x1C3, m.config0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
      CHECK(c.lit_shape == (pica::kLitPrimary | m.shape));
      CHECK((c.sources & (1u << pica::kSrcTexture1 | 1u << pica::kSrcTexture2)) == m.unit_bit);
    }
  }
  // One lookup (lighting_lut_at()), entries we wrote: entry e's value 16 e, delta 8 (the
  // identity under unsigned indexing: value e / 256, delta 1 / 256); entry 3 a negative delta
  // (sign bit 23) of magnitude 0x400 (0.5), entry 255 value 0xFFF.
  {
    float lut[256];
    for (uint32_t e = 0; e < 256; ++e) lut[e] = float(16 * e | 8u << 12);
    lut[3] = float(48 | 0x400u << 12 | 1u << 23);
    lut[255] = float(0xFFF | 8u << 12);
    auto at = [&](bool abs, float x, float want) {
      const float got = pica::lighting_lut_at(lut, abs, x);
      if (fabsf(got - want) <= 1e-6f) return true;
      printf("lut abs %d x %f: got %.7f want %.7f\n", abs, double(x), double(got), double(want));
      return false;
    };
    CHECK(at(true, 0.5f, 0.5f));                        // entry 128, fraction 0
    CHECK(at(true, 0.5f + 0.5f / 256, 0.5f + 0.5f / 256));  // fraction 0.5 of the delta
    CHECK(at(true, -0.25f, 0));                         // below 0: entry 0
    CHECK(at(true, 1.0f, 0xFFF / 4096.0f + 1 / 256.0f));  // entry 255, fraction 1
    CHECK(at(true, 3.25f / 256, 3 / 256.0f - 0.5f * 0.25f));  // entry 3's negative delta
    CHECK(at(false, 0.5f, 64 / 256.0f));                // signed: entry 64
    CHECK(at(false, -0.5f, 192 / 256.0f));              // entry -64, byte 192
    CHECK(at(false, -1.0f, 128 / 256.0f));              // entry -128, byte 128
    CHECK(at(false, -0.25f / 128, 0xFFF / 4096.0f + 0.75f / 256));  // entry -1 (255), 0.75
    CHECK(at(false, 1.0f, 127 / 256.0f + 1 / 256.0f));  // entry 127, fraction 1
  }
  // The colour (lighting_setup()): the base's lights 2 and 5 (ambient R 0x5A, G 0x88, B 0x8D
  // each) over the global 0x10, 0x10, 0x10: R 0x10 + 2 x 0x5A = 0xC4; G 0x120 and B 0x12A
  // saturate at 0xFF. Alpha 1.0. Through combiner_run(): stage 0 RGB Modulate(source 1,
  // texture 0), alpha Modulate(primary, texture 0).
  auto rgba = [](const float* o, float r, float g, float b, float a) {
    const bool ok = o[0] == r && o[1] == g && o[2] == b && o[3] == a;
    if (!ok) printf("got %.7f %.7f %.7f %.7f\n", o[0], o[1], o[2], o[3]);
    return ok;
  };
  {
    pica::Gpu g;
    base(g);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit && !c.unknown_rgb &&
          !c.unknown_alpha && c.unknown_reg == 0 && (c.sources >> pica::kSrcFragPrimary & 1));
    CHECK(rgba(c.lit_primary, 0xC4 / 255.0f, 1, 1, 1));
    const float primary[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    const float texel[3][4] = {{0.5f, 0.25f, 0.75f, 0.5f}, {}, {}};
    float out[4];
    pica::combiner_run(c, primary, texel, out);
    CHECK(rgba(out, 0xC4 / 255.0f * 0.5f, 0.25f, 0.75f, 0.25f));
  }
  // One light (NUM_LIGHTS 0): light 2 alone, 0x6A, 0x98, 0x9D. Three lights (NUM_LIGHTS 2,
  // PERMUTATION 7, 2, 4): each light its own ambient, light 0's (0xFF in each channel) not
  // enabled and not counted; the global 0. Nothing saturates.
  {
    pica::Gpu g;
    base(g);
    set(g, 0x1C2, 0);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    CHECK(rgba(c.lit_primary, 0x6A / 255.0f, 0x98 / 255.0f, 0x9D / 255.0f, 1));
    pica::Gpu h;
    base(h);
    set(h, 0x1C0, 0);
    set(h, 0x1C2, 2);
    set(h, 0x1D9, 0x427);
    set(h, pica::light_reg(0) + 3, 0x0FF3FCFF);
    set(h, pica::light_reg(7) + 3, 0x02000010);  // R 0x20, G 0, B 0x10
    set(h, pica::light_reg(2) + 3, 0x0100C000);  // R 0x10, G 0x30, B 0
    set(h, pica::light_reg(4) + 3, 0x00802008);  // R 0x08, G 0x08, B 0x08
    CHECK(pica::combiner_config(h, &c) == pica::kNumRegs && c.lit);
    CHECK(rgba(c.lit_primary, 0x38 / 255.0f, 0x38 / 255.0f, 0x18 / 255.0f, 1));
    // Source 1's alpha read (stage 0 alpha Replace of source 1): 1.0.
    set(h, 0x0C0, 0x0E310E31);
    set(h, 0x0C2, 0);
    CHECK(pica::combiner_config(h, &c) == pica::kNumRegs && c.lit);
    const float none[3][4] = {};
    float out[4];
    pica::combiner_run(c, none[0], none, out);
    CHECK(rgba(out, 0x38 / 255.0f, 0x38 / 255.0f, 0x18 / 255.0f, 1));
  }
  // A light with a diffuse colour (light 5, R 0x10, G 0x10, B 0x10, directional, towards
  // (0, 0, 1)): what stops for it alone, one register changed per case.
  {
    const struct {
      uint32_t reg, value, want;
      const char* why;
    } lit[] = {
        {0, 0, pica::kNumRegs, kPrimary},
        {kL5 + 9, 0, pica::kNumRegs, kPrimary},                // positional
        {kL2 + 9, 0, pica::kNumRegs, kPrimary},                // light 2 positional, diffuse 0
        {kL5 + 5, 0, pica::kNumRegs, kPrimary},                // (0, 0, 0): L^ = 0
        {kL5 + 5, 0x8000, pica::kNumRegs, kPrimary},           // (0, 0, -0): the same
        {kL5 + 5, 0x0001, pica::kNumRegs, kPrimary},           // Z exponent 0: zero
        {kL5 + 5, 0x7C00, kL5 + 5, kInf},                      // Z infinite
        {kL5 + 5, 0xFE00, kL5 + 5, kInf},                      // Z NaN
        {kL5 + 4, 0x00007C00, kL5 + 4, kInf},                  // X infinite
        {kL5 + 4, 0xFC000000, kL5 + 4, kInf},                  // Y minus infinity
        {kL5 + 5, 0x00013C00, kL5 + 5, kUnlisted},             // Z bit 16
        {0x1D4, 0, 0x1D4, kUnlisted},                          // 0x1D4 other than 1
        {0x1D4, 3, 0x1D4, kUnlisted},
        {0x1D4, 0x101, 0x1D4, kUnlisted},                      // 1 in bits 0-1, bit 8 set
        {kL5 + 5, 0x80003C00, kL5 + 5, kUnlisted},             // Z bit 31
        {0x1C4, kConfig1 & ~(1u << 16), pica::kNumRegs, kPrimary},  // D0 enabled
        {0x1C4, kConfig1 & ~(1u << 17), pica::kNumRegs, kPrimary},  // D1 with specular1 0
        {kL5 + 9, 3, kL5 + 9, kTwoSided},
    };
    for (uint32_t n = 0; n < sizeof lit / sizeof *lit; ++n) {
      pica::Gpu g;
      base(g);
      set(g, kL5 + 2, 0x01004010);
      if (lit[n].reg != 0) set(g, lit[n].reg, lit[n].value);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      const bool ok = got == lit[n].want &&
                      (lit[n].why == nullptr
                           ? c.stop_why == nullptr
                           : c.stop_why != nullptr && strcmp(c.stop_why, lit[n].why) == 0);
      if (!ok) printf("diffuse case %u: 0x%03X %s\n", n, got, c.stop_why ? c.stop_why : "-");
      CHECK(ok);
    }
  }
  // A light whose four colours (specular0, specular1, diffuse, ambient) are all 0 adds no term:
  // its shadow, spot light and distance attenuation then scale only 0 and pass. One colour other
  // than 0 keeps the stop, as does a coloured enabled light beside a zero one.
  {
    const struct {
      uint32_t id, bit;
      const char* why;
    } flags[] = {
        {5, 5, kLightShadow},  // light 5's shadow
        {2, 10, kSpot},        // light 2's spot light
        {5, 29, kAtten},       // light 5's distance attenuation
    };
    for (const auto& f : flags) {
      pica::Gpu g;
      base(g);
      for (uint32_t id : {2u, 5u}) {
        const uint32_t b = pica::light_reg(id);
        for (uint32_t k = 0; k < 4; ++k) set(g, b + k, 0);
      }
      set(g, 0x1C4, kConfig1 & ~(1u << f.bit));
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs)
        printf("zero light flag bit %u: 0x%03X %s\n", f.bit, got, c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit && c.stop_why == nullptr);
    }
    // Only the zero light's factor is let through: light 5's attenuation on, its colours 0,
    // light 2 still coloured and its attenuation off; light 2's attenuation too stops.
    {
      pica::Gpu g;
      base(g);
      const uint32_t b = pica::light_reg(5);
      for (uint32_t k = 0; k < 4; ++k) set(g, b + k, 0);
      set(g, 0x1C4, kConfig1 & ~(1u << 29));
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit && c.stop_why == nullptr);
      set(g, 0x1C4, kConfig1 & ~(1u << 29) & ~(1u << 26));
      CHECK(pica::combiner_config(g, &c) == 0x1C4 && c.stop_why != nullptr &&
            strcmp(c.stop_why, kAtten) == 0);
    }
    // Any one of the four colours other than 0 keeps the stop on every flag (source 1 read).
    for (const auto& f : flags) {
      for (uint32_t lit = 0; lit < 4; ++lit) {
        pica::Gpu g;
        base(g);
        for (uint32_t id : {2u, 5u}) {
          const uint32_t b = pica::light_reg(id);
          for (uint32_t k = 0; k < 4; ++k) set(g, b + k, 0);
        }
        set(g, pica::light_reg(f.id) + lit, 0x01004010);
        set(g, 0x1C4, kConfig1 & ~(1u << f.bit));
        pica::Combiner c;
        const uint32_t got = pica::combiner_config(g, &c);
        const bool ok = got == 0x1C4 && c.stop_why != nullptr &&
                        strcmp(c.stop_why, f.why) == 0;
        if (!ok)
          printf("coloured light flag bit %u colour %u: 0x%03X %s\n", f.bit, lit, got,
                 c.stop_why ? c.stop_why : "-");
        CHECK(ok);
      }
    }
  }
  // The lights lighting_setup() hands on: those with a diffuse colour, in the permutation's
  // order (2, then 5), each its unit light vector and its colour marked 1.0; then the end mark.
  // The vectors' float1.5.10 components: 0x389E is (1 + 0x9E / 1024) / 2 = 0.5771484 (exponent
  // 14, bias 15), the same in X, Y and Z, so (1, 1, 1) / sqrt(3) once normalized; X 1.0 (0x3C00)
  // and Z 2.0 (0x4000) give (1, 0, 2) / sqrt(5); Y in bits 16-31; the sign bit; exponent 0 a zero.
  {
    pica::Gpu g;
    base(g);
    set(g, kL5 + 2, 0x08010020);  // R 0x80, G 0x40, B 0x20
    set(g, kL5 + 4, 0x389E389E);
    set(g, kL5 + 5, 0x389E);
    set(g, kL2 + 2, 0x0FF00000);  // R 0xFF
    set(g, kL2 + 4, 0x00003C00);
    set(g, kL2 + 5, 0x4000);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    const float r3 = 1 / sqrtf(3.0f), r5 = 1 / sqrtf(5.0f);
    CHECK(vec(c.lit_light[0], r5, 0, 2 * r5) && c.lit_light[0][3] == 0);
    CHECK(vec(c.lit_light[1], 1, 0, 0) && c.lit_light[1][3] == 1);
    CHECK(vec(c.lit_light[2], r3, r3, r3));
    CHECK(vec(c.lit_light[3], 0x80 / 255.0f, 0x40 / 255.0f, 0x20 / 255.0f) &&
          c.lit_light[3][3] == 1);
    CHECK(c.lit_light[5][3] == 0);
    // The ambient part as before (light 2 and 5's ambients over the global).
    CHECK(rgba(c.lit_primary, 0xC4 / 255.0f, 1, 1, 1));
    set(g, kL2 + 4, 0x3C000000);  // Y 1.0
    set(g, kL2 + 5, 0xBC00);      // Z -1.0
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    CHECK(vec(c.lit_light[0], 0, 1 / sqrtf(2.0f), -1 / sqrtf(2.0f)));
    set(g, kL2 + 4, 0x00000001);  // X exponent 0: 0, so (0, 0, -1)
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    CHECK(vec(c.lit_light[0], 0, 0, -1));
    set(g, kL2 + 2, 0);  // light 2 without a diffuse colour: light 5 first, then the end
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    CHECK(vec(c.lit_light[0], r3, r3, r3) && c.lit_light[1][3] == 1 && c.lit_light[3][3] == 0);
  }
  // A light vector of length 0, +0 and -0 in every component (the port's L^ = 0): light 5 is
  // handed on with the vector
  // (0, 0, 0), no NaN, its colour marked 1.0, and per fragment it adds no diffuse term, so the
  // primary colour is light 2's diffuse over the global ambient, the same as with light 5's
  // diffuse colour 0. The ambients 0, so nothing saturates: R 0x10 + 0x40, G and B 0x10.
  for (const uint32_t z : {0x0000u, 0x8000u}) {
    pica::Gpu g;
    base(g);
    set(g, kL5 + 3, 0);
    set(g, kL2 + 3, 0);
    set(g, kL5 + 2, 0x08010020);  // R 0x80, G 0x40, B 0x20
    set(g, kL5 + 4, z << 16 | z);
    set(g, kL5 + 5, z);
    set(g, kL2 + 2, 0x04000000);  // R 0x40, towards (0, 0, 1)
    pica::Combiner c;
    const uint32_t got = pica::combiner_config(g, &c);
    if (got != pica::kNumRegs)
      printf("zero 0x%04X: 0x%03X %s\n", z, got, c.stop_why ? c.stop_why : "-");
    CHECK(got == pica::kNumRegs && c.lit);
    CHECK(vec(c.lit_light[0], 0, 0, 1) && c.lit_light[1][3] == 1);
    for (uint32_t k = 0; k < 3; ++k) CHECK(c.lit_light[2][k] == 0 && !isnan(c.lit_light[2][k]));
    CHECK(vec(c.lit_light[3], 0x80 / 255.0f, 0x40 / 255.0f, 0x20 / 255.0f) &&
          c.lit_light[3][3] == 1 && c.lit_light[5][3] == 0);
    const float ups[3][4] = {{0, 0, 1, 0}, {1, 0, 0, 0}, {0.3f, -0.4f, 0.5f, 0.6f}};
    for (const auto& up : ups) {
      float out[4];
      pica::lighting_fragment(c.lit_primary, c.lit_light, up, out);
      for (uint32_t k = 0; k < 4; ++k) CHECK(!isnan(out[k]));
      pica::Gpu h;
      base(h);
      set(h, kL5 + 3, 0);
      set(h, kL2 + 3, 0);
      set(h, kL2 + 2, 0x04000000);
      pica::Combiner d;
      CHECK(pica::combiner_config(h, &d) == pica::kNumRegs && d.lit_light[3][3] == 0);
      float alone[4];
      pica::lighting_fragment(d.lit_primary, d.lit_light, up, alone);
      CHECK(rgba(out, alone[0], alone[1], alone[2], alone[3]));
    }
    float out[4];
    pica::lighting_fragment(c.lit_primary, c.lit_light, ups[0], out);
    CHECK(rgba(out, 0x50 / 255.0f, 0x10 / 255.0f, 0x10 / 255.0f, 1));
  }
  // A direction along one axis other than Z is not the zero vector: Y alone (0, 1, 0), X alone
  // (1, 0, 0), each with Z 0. And the permutation's order, not the IDs': PERMUTATION 0x25 hands
  // on light 5 first, then light 2.
  {
    const uint32_t axis[2][2] = {{0x3C000000, 1}, {0x00003C00, 0}};  // XY, the axis set
    for (const auto& a : axis) {
      pica::Gpu g;
      base(g);
      set(g, kL5 + 2, 0x01004010);
      set(g, kL5 + 4, a[0]);
      set(g, kL5 + 5, 0);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs)
        printf("axis %u: 0x%03X %s\n", a[1], got, c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit);
      CHECK(vec(c.lit_light[0], a[1] == 0, a[1] == 1, 0) && c.lit_light[1][3] == 1);
    }
    pica::Gpu g;
    base(g);
    set(g, 0x1D9, 0x25);
    set(g, kL5 + 2, 0x08010020);
    set(g, kL5 + 4, 0x3C000000);  // light 5 towards (0, 1, 0)
    set(g, kL5 + 5, 0);
    set(g, kL2 + 2, 0x0FF00000);  // light 2 towards (0, 0, 1), the base's
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    CHECK(vec(c.lit_light[0], 0, 1, 0) &&
          vec(c.lit_light[1], 0x80 / 255.0f, 0x40 / 255.0f, 0x20 / 255.0f));
    CHECK(vec(c.lit_light[2], 0, 0, 1) && vec(c.lit_light[3], 1, 0, 0) &&
          c.lit_light[5][3] == 0);
  }
  // The edges of the zero vector: f16() reads exponent 0 as
  // a zero (its ASSUMPTION), so a vector of denormals only is the zero vector and is handed on as
  // L^ = 0, not normalized to a unit vector; the smallest normal value (exponent 1, 2^-14) is no
  // zero and normalizes to a unit vector; a -0 beside a non-zero component is no zero vector.
  {
    const struct {
      uint32_t xy, z;
      float l[3];
    } edges[] = {
        {0x00000001, 0x0000, {0, 0, 0}},  // X the smallest denormal, Y, Z +0: zero
        {0x83FF0000, 0x0000, {0, 0, 0}},  // Y the largest denormal of sign -: zero
        {0x00000000, 0x8001, {0, 0, 0}},  // Z a denormal of sign -: zero
        {0x00000400, 0x0000, {1, 0, 0}},  // X 2^-14, the smallest normal value: (1, 0, 0)
        {0x84000000, 0x8000, {0, -1, 0}},  // Y -2^-14 beside -0: (0, -1, 0)
        {0x80000000, 0x3C00, {0, 0, 1}},  // Y -0, Z 1: (0, 0, 1)
    };
    for (const auto& e : edges) {
      pica::Gpu g;
      base(g);
      set(g, kL5 + 2, 0x01004010);
      set(g, kL5 + 4, e.xy);
      set(g, kL5 + 5, e.z);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs || !vec(c.lit_light[0], e.l[0], e.l[1], e.l[2]))
        printf("edge 0x%08X 0x%04X: 0x%03X %f %f %f\n", e.xy, e.z, got, c.lit_light[0][0],
               c.lit_light[0][1], c.lit_light[0][2]);
      CHECK(got == pica::kNumRegs && c.lit);
      CHECK(vec(c.lit_light[0], e.l[0], e.l[1], e.l[2]) && c.lit_light[1][3] == 1);
      for (uint32_t k = 0; k < 3; ++k) CHECK(!isnan(c.lit_light[0][k]));
    }
    // The order of the vector's checks: a light that adds nothing (the base's diffuse 0, source
    // 2 not read) is let through before its vector is read, an infinite Z or a NaN Y included.
    const uint32_t odd[2][2] = {{kL5 + 5, 0x7C00}, {kL5 + 4, 0xFE000000}};
    for (const auto& o : odd) {
      const char* why = nullptr;
      const uint32_t got = judge(o[0], o[1], &why);
      if (got != pica::kNumRegs) printf("odd 0x%03X: 0x%03X %s\n", o[0], got, why ? why : "-");
      CHECK(got == pica::kNumRegs);
    }
  }
  // The normal (lighting_normal()): the quaternion normalized, (0, 0, 1) rotated by q v q*.
  {
    const float s = sqrtf(0.5f);
    const float k = sqrtf(0.9f);  // s for n = (0.6, 0, 0.8): sqrt((1 + 0.8) / 2)
    const struct {
      float q[4], n[3];
    } normals[] = {
        {{0, 0, 1, 0}, {0, 0, 1}},           // for n = (0, 0, 1)
        {{0, 0, 0, 1}, {0, 0, 1}},           // the identity
        {{0, s, 0, s}, {1, 0, 0}},           // 90 degrees about y: z to x (the w terms' sign)
        {{s, 0, 0, s}, {0, -1, 0}},          // 90 degrees about x: z to -y
        {{0.3f / k, 0, k, 0}, {0.6f, 0, 0.8f}},  // for n = (0.6, 0, 0.8)
        {{1, 0, 0, 0}, {0, 0, -1}},          // where 1 + n.z <= 0
        {{0, 0, 3, 0}, {0, 0, 1}},           // not unit: normalized first
        {{0, 0, 0, 0}, {0, 0, 0}},           // zero: no rotation, no normal
    };
    for (const auto& t : normals) {
      float n[3];
      pica::lighting_normal(t.q, n);
      CHECK(vec(n, t.n[0], t.n[1], t.n[2]));
    }
  }
  // One fragment (lighting_fragment()), every term by hand: the ambient part (0.1, 0.2, 0.3),
  // light A (0.5, 0.25, 0.125) and light B (0.9, 0.1, 0), the normal (0, 0, 1) unless named.
  {
    const float amb[4] = {0.1f, 0.2f, 0.3f, 1};
    const float up[4] = {0, 0, 1, 0};
    float light[2 * pica::kMaxLights][4] = {};
    auto one = [&](float lx, float ly, float lz, const float* q, float r, float g, float b) {
      light[0][0] = lx, light[0][1] = ly, light[0][2] = lz;
      light[1][0] = 0.5f, light[1][1] = 0.25f, light[1][2] = 0.125f, light[1][3] = 1;
      float out[4];
      pica::lighting_fragment(amb, light, q, out);
      return vec(out, r, g, b) && out[3] == 1;
    };
    CHECK(one(0, 0, 1, up, 0.6f, 0.45f, 0.425f));            // L . N = 1
    CHECK(one(0.6f, 0, 0.8f, up, 0.5f, 0.4f, 0.4f));         // L . N = 0.8
    CHECK(one(0, 0, -1, up, 0.1f, 0.2f, 0.3f));              // facing away: 0, not -1
    CHECK(one(1, 0, 0, up, 0.1f, 0.2f, 0.3f));               // at right angles: 0
    const float zero[4] = {0, 0, 0, 0};
    CHECK(one(0, 0, 1, zero, 0.1f, 0.2f, 0.3f));             // no normal: the ambient
    const float s = sqrtf(0.5f);
    const float side[4] = {0, s, 0, s};                      // the normal (1, 0, 0)
    CHECK(one(1, 0, 0, side, 0.6f, 0.45f, 0.425f));
    // Light B too: R 0.1 + 0.5 + 0.9 clamps at 1.0; a third entry not marked is not added.
    light[2][2] = 1;
    light[3][0] = 0.9f, light[3][1] = 0.1f, light[3][3] = 1;
    light[4][2] = 1;
    light[5][0] = light[5][1] = light[5][2] = 1, light[5][3] = 0;
    CHECK(one(0, 0, 1, up, 1, 0.55f, 0.425f));
    // The ambient part full in G: the light's G clamps with it.
    const float full[4] = {0.1f, 1, 0.3f, 1};
    float out[4];
    pica::lighting_fragment(full, light, up, out);
    CHECK(vec(out, 1, 1, 0.425f));
  }
  // Through combiner_run(): source 1 the fragment's colour given, else the ambient part.
  {
    pica::Gpu g;
    base(g);
    set(g, kL5 + 2, 0x08010020);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    const float primary[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    const float texel[3][4] = {{0.5f, 0.25f, 0.75f, 0.5f}, {}, {}};
    const float up[4] = {0, 0, 1, 0};
    float lit[4], out[4];
    pica::lighting_fragment(c.lit_primary, c.lit_light, up, lit);
    CHECK(rgba(lit, 1, 1, 1, 1));  // 0xC4 + 0x80 in R saturates; G and B already full
    set(g, kL5 + 3, 0);
    set(g, kL2 + 3, 0);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    pica::lighting_fragment(c.lit_primary, c.lit_light, up, lit);
    CHECK(vec(lit, 0x90 / 255.0f, 0x50 / 255.0f, 0x30 / 255.0f));  // the global 0x10 each
    pica::combiner_run(c, primary, texel, out, lit);
    CHECK(vec(out, 0x90 / 255.0f * 0.5f, 0x50 / 255.0f * 0.25f, 0x30 / 255.0f * 0.75f));
    pica::combiner_run(c, primary, texel, out);
    CHECK(vec(out, 0x10 / 255.0f * 0.5f, 0x10 / 255.0f * 0.25f, 0x10 / 255.0f * 0.75f));
  }
  // Fresnel selector 1 with one light (runtime/pica/lighting.cpp): accepted with FR on, reads
  // the FR table (table 3) at input 0-3 with the D0 abs rule and scale, reads 1.0 where the
  // environment configuration has no FR table; stops at more than one light, selector 2/3,
  // input 4/5/6/7, scale 4/5, or FR off; the vertex inputs follow lit_needs_view()/lit_needs_quat().
  {
    static const char kFrMulti[] = "Fresnel with more than one light: not implemented";
    static const char kFrInput[] =
        "selects an FR input of the spot direction or the tangent: not implemented";
    static const char kFrOff[] = "selects fresnel with the FR table disabled: not implemented";
    auto fr_base = [](pica::Gpu& g, uint32_t env, uint32_t sel, uint32_t scale = 0) {
      base(g);
      set(g, 0x1C2, 0);  // one light: light 2 from the low nibble of PERMUTATION 0x52
      set(g, 0x1C3, kConfig0 | 1u << 2 | env << 4);
      set(g, 0x1C4, kConfig1 & ~(1u << 19));  // FR on
      set(g, 0x1D1, sel << 12);
      set(g, 0x1D2, scale << 12);
    };
    // One light, FR available in configurations 1, 3, 5, 6 and 8 (configuration 7): shape and
    // the FR table (table 3), not D0's (table 0). Input N . V (2) needs the view vector.
    for (uint32_t env : {1u, 3u, 5u, 6u, 8u}) {
      pica::Gpu g;
      fr_base(g, env, 2);
      set(g, 0x1C5, 0u << 8);
      set(g, 0x1C8, 0x111111);
      set(g, 0x1C5, 3u << 8);
      set(g, 0x1C8, 0xABCDEF);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs) printf("FR env %u: 0x%03X %s\n", env, got,
                                        c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit && c.stop_why == nullptr);
      CHECK((c.lit_shape & pica::kLitFresnel) != 0 &&
            pica::lit_fr_selector(c.lit_shape) == 2 &&
            (c.lit_shape & pica::kLitFrAbs) != 0 && pica::lit_fr_scale(c.lit_shape) == 1.0f);
      CHECK(pica::lit_needs_quat(c.lit_shape) && pica::lit_needs_view(c.lit_shape));
      CHECK(c.lit_lut[0] == 0 && c.lit_fr_lut[0] == float(0xABCDEF));
      CHECK(c.lit_lut[1] == 0 && c.lit_fr_lut[1] == 0);
    }
    // Configurations 0, 2 and 4 have no FR table: accepted, FR reads 1.0 (no FR shape bits).
    for (uint32_t env : {0u, 2u, 4u}) {
      pica::Gpu g;
      fr_base(g, env, 2);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs)
        printf("FR no table env %u: 0x%03X %s\n", env, got, c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit && (c.lit_shape & pica::kLitFresnel) == 0);
    }
    // Two lights: stop at NUM_LIGHTS with the ticket's reason.
    {
      pica::Gpu g;
      base(g);
      set(g, 0x1C3, kConfig0 | 1u << 2 | 1u << 4);
      set(g, 0x1C4, kConfig1 & ~(1u << 19));
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == 0x1C2 && c.stop_why != nullptr &&
            strcmp(c.stop_why, kFrMulti) == 0);
    }
    // Selectors 2 and 3 stop where selector 1 does, whichever colours the combiner reads: more
    // than one light, the FR table off, an input of the spot direction, scale 4.
    for (uint32_t fresnel : {2u, 3u}) {
      for (uint32_t reads : {0x00010001u, 0x00020002u}) {
        const struct {
          uint32_t reg, value, want;
          const char* why;
        } stops[] = {
            {0x1C2, 1, 0x1C2, kFrMulti},
            {0x1C4, kConfig1, 0x1C4, kFrOff},
            {0x1D1, 4u << 12, 0x1D1, kFrInput},
            {0x1D2, 4u << 12, 0x1D2, kUnlisted},
        };
        for (const auto& t : stops) {
          pica::Gpu g;
          fr_base(g, 1, 2);
          set(g, 0x1C3, kConfig0 | fresnel << 2 | 1u << 4);
          set(g, 0x0C0, reads);
          set(g, 0x0C2, 0);
          set(g, t.reg, t.value);
          pica::Combiner c;
          const uint32_t got = pica::combiner_config(g, &c);
          const bool ok = got == t.want && c.stop_why != nullptr && strcmp(c.stop_why, t.why) == 0;
          if (!ok)
            printf("FR %u reads %08X: 0x%03X %s\n", fresnel, reads, got,
                   c.stop_why ? c.stop_why : "-");
          CHECK(ok);
        }
      }
    }
    // FR off (CONFIG1 bit 19 set) with selector 1: stop by name at CONFIG1.
    {
      pica::Gpu g;
      fr_base(g, 1, 2);
      set(g, 0x1C4, kConfig1);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == 0x1C4 && c.stop_why != nullptr &&
            strcmp(c.stop_why, kFrOff) == 0);
    }
    // FR input selector: 0-3 pass, 4 and 5 stop by name, 6 and 7 are unlisted; scale 4 and 5
    // stop at LUTINPUT_SCALE, 0-3, 6 and 7 pass.
    for (uint32_t sel = 0; sel < 8; ++sel) {
      pica::Gpu g;
      fr_base(g, 1, sel);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (sel < 4) {
        CHECK(got == pica::kNumRegs && c.lit && pica::lit_fr_selector(c.lit_shape) == sel);
      } else if (sel == 4 || sel == 5) {
        CHECK(got == 0x1D1 && c.stop_why != nullptr && strcmp(c.stop_why, kFrInput) == 0);
      } else {
        CHECK(got == 0x1D1 && c.stop_why != nullptr && strcmp(c.stop_why, kUnlisted) == 0);
      }
    }
    for (uint32_t scale = 0; scale < 8; ++scale) {
      pica::Gpu g;
      fr_base(g, 1, 2, scale);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (scale == 4 || scale == 5) {
        CHECK(got == 0x1D2 && c.stop_why != nullptr && strcmp(c.stop_why, kUnlisted) == 0);
      } else {
        CHECK(got == pica::kNumRegs && c.lit && pica::lit_fr_scale(c.lit_shape) ==
                                                     (scale == 6 ? 0.25f
                                                      : scale == 7 ? 0.5f
                                                                  : float(1u << scale)));
      }
    }
    // The FR inputs and the vertex outputs they need: N . H, V . H and N . V need the view;
    // L . N does not for a directional light. N . H, V . H and L . N need the light's vector,
    // so its entry is present even with diffuse and specular 0. A positional light under L . N
    // is evaluated per fragment: its stored vector is the raw position (w 1) and it needs view.
    for (uint32_t sel = 0; sel < 4; ++sel) {
      pica::Gpu g;
      fr_base(g, 1, sel);
      set(g, 0x142, 0);  // light 2 diffuse 0
      set(g, 0x140, 0);  // specular0 0 (source 2 is not read anyway)
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
      CHECK(pica::lit_needs_quat(c.lit_shape));
      CHECK(pica::lit_needs_view(c.lit_shape) == (sel == 0 || sel == 1 || sel == 2));
      CHECK((c.lit_light[1][3] != 0) == (sel != 2));
    }
    {
      // Light 2 positional, position (0, 3, 5), FR input L . N.
      pica::Gpu g;
      fr_base(g, 1, 3);
      set(g, 0x142, 0);
      set(g, 0x140, 0);
      set(g, pica::light_reg(2) + 9, 0);
      set(g, pica::light_reg(2) + 4, 0x42000000);  // Y 3.0 (float1.5.10 0x4200 in bits 16-31)
      set(g, pica::light_reg(2) + 5, 0x4500);      // Z 5.0
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs)
        printf("positional FR L.N: 0x%03X %s\n", got, c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit);
      CHECK((c.lit_shape & pica::kLitPositional) != 0 && pica::lit_needs_view(c.lit_shape));
      CHECK(vec(c.lit_light[0], 0, 3, 5) && c.lit_light[0][3] == 1);
      CHECK(c.lit_light[1][3] == 1);
    }
    // A zero-colour light whose vector a Fresnel input reads still contributes the FR term:
    // its per-light shadow and spot light enabled stop at CONFIG1, as on a coloured light; its
    // distance attenuation scales only the light's colours and changes nothing (below). With FR unavailable or input N . V (no light vector read), they pass.
    {
      const struct {
        uint32_t bit;
        const char* why;
      } flags[] = {
          {2, kLightShadow},  // light 2's shadow
          {10, kSpot},        // light 2's spot light
      };
      for (uint32_t sel : {0u, 1u, 3u}) {
        for (const auto& f : flags) {
          pica::Gpu g;
          fr_base(g, 1, sel);
          for (uint32_t k = 0; k < 4; ++k) set(g, pica::light_reg(2) + k, 0);
          set(g, 0x1C4, (kConfig1 & ~(1u << 19)) & ~(1u << f.bit));
          pica::Combiner c;
          const uint32_t got = pica::combiner_config(g, &c);
          const bool ok = got == 0x1C4 && c.stop_why != nullptr &&
                          strcmp(c.stop_why, f.why) == 0;
          if (!ok)
            printf("FR zero light sel %u bit %u: 0x%03X %s\n", sel, f.bit, got,
                   c.stop_why ? c.stop_why : "-");
          CHECK(ok);
        }
        pica::Gpu g;
        fr_base(g, 1, sel);
        for (uint32_t k = 0; k < 4; ++k) set(g, pica::light_reg(2) + k, 0);
        pica::Combiner c;
        CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit &&
              c.lit_light[1][3] != 0);
      }
      for (uint32_t env : {0u, 2u, 4u, 1u}) {
        const uint32_t sel = env == 1 ? 2 : 3;
        for (const auto& f : flags) {
          pica::Gpu g;
          fr_base(g, env, sel);
          for (uint32_t k = 0; k < 4; ++k) set(g, pica::light_reg(2) + k, 0);
          set(g, 0x1C4, (kConfig1 & ~(1u << 19)) & ~(1u << f.bit));
          pica::Combiner c;
          const uint32_t got = pica::combiner_config(g, &c);
          if (got != pica::kNumRegs)
            printf("FR no light vector env %u sel %u bit %u: 0x%03X %s\n", env, sel, f.bit,
                   got, c.stop_why ? c.stop_why : "-");
          CHECK(got == pica::kNumRegs && c.lit && c.stop_why == nullptr);
        }
      }
    }
    // A draw that reads only source 2 does not read the FR term (the primary alpha): a
    // zero-colour light whose vector would feed FR adds nothing, so its per-light factors and
    // its unused vector pass as before.
    {
      const uint32_t bits[] = {2u, 10u, 26u};  // light 2 shadow, spot light, attenuation
      for (uint32_t bit : bits) {
        pica::Gpu g;
        fr_base(g, 1, 3);  // FR available, input L . N
        set(g, 0x0C0, 0x0E300E32);  // source 2 only
        for (uint32_t k = 0; k < 4; ++k) set(g, pica::light_reg(2) + k, 0);
        set(g, 0x1C4, (kConfig1 & ~(1u << 19)) & ~(1u << bit));
        pica::Combiner c;
        const uint32_t got = pica::combiner_config(g, &c);
        if (got != pica::kNumRegs)
          printf("FR source 2 zero light bit %u: 0x%03X %s\n", bit, got,
                 c.stop_why ? c.stop_why : "-");
        CHECK(got == pica::kNumRegs && c.stop_why == nullptr && c.lit);
        CHECK((c.lit_shape & pica::kLitFresnel) == 0 && c.lit_light[1][3] == 0);
      }
      // The unused light's vector is not checked: Z upper bits, a non-finite component and
      // 0x1D4 other than 1 all pass on that draw.
      for (uint32_t n = 0; n < 3; ++n) {
        pica::Gpu g;
        fr_base(g, 1, 3);
        set(g, 0x0C0, 0x0E300E32);
        for (uint32_t k = 0; k < 4; ++k) set(g, pica::light_reg(2) + k, 0);
        if (n == 0) set(g, pica::light_reg(2) + 5, 0x10000);
        else if (n == 1) set(g, pica::light_reg(2) + 4, 0x7C00);
        else set(g, 0x1D4, 0);
        pica::Combiner c;
        const uint32_t got = pica::combiner_config(g, &c);
        if (got != pica::kNumRegs)
          printf("FR source 2 zero light vector case %u: 0x%03X %s\n", n, got,
                 c.stop_why ? c.stop_why : "-");
        CHECK(got == pica::kNumRegs && c.stop_why == nullptr && c.lit);
      }
    }
    // Both tables at once: environment configuration 3, D0 and FR on, source 2 and
    // source 1 read; D0 table 0 and FR table 3 are separate.
    {
      pica::Gpu g;
      fr_base(g, 3, 2);
      // Stage 0 reads source 2's RGB and source 1's alpha.
      set(g, 0x0C0, 0x0EE10E32);
      set(g, 0x1C4, kConfig1 & ~(1u << 19) & ~(1u << 16));  // FR and D0 on
      set(g, 0x1D1, 2u << 12 | 2u);  // FR N . V, D0 N . V
      set(g, 0x1C5, 0u << 8);
      set(g, 0x1C8, 0x123456);
      set(g, 0x1C5, 3u << 8);
      set(g, 0x1C8, 0x654321);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs)
        printf("FR and D0: 0x%03X %s\n", got, c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit);
      CHECK((c.lit_shape & (pica::kLitD0 | pica::kLitFresnel)) ==
            (pica::kLitD0 | pica::kLitFresnel));
      CHECK(c.lit_lut[0] == float(0x123456) && c.lit_fr_lut[0] == float(0x654321));
    }
    // Per fragment (lighting_colours()): the FR table is the identity under unsigned indexing
    // (entry i: value 16 i, delta 8), input N . V with view (0, 3, 4) (V^ = (0, 0.6, 0.8)) and
    // normal (0, 0, 1): 0.8; abs off halves it to 0.4; scale 0.5x halves it; scale 2x clamps at
    // 1; negative with abs on clamps to 0, abs off gives 0.6; with no FR table alpha is 1.0
    // unscaled; N . H gives 0.75895, V . H 0.94868, L . N 0.8; a positional light uses P + view.
    auto fr_gpu = [&](pica::Gpu& g, uint32_t env, uint32_t sel, uint32_t scale, bool abs_off) {
      fr_base(g, env, sel, scale);
      if (abs_off) set(g, 0x1D0, 1u << 13);
      set(g, 0x1C0, 0);
      set(g, pica::light_reg(2) + 3, 0);  // ambient 0: primary RGB black
      set(g, pica::light_reg(2) + 2, 0);  // diffuse 0
      set(g, 0x1C5, 3u << 8);
      for (uint32_t i = 0; i < 256; ++i) set(g, 0x1C8 + i % 8, 16 * i | 8u << 12);
    };
    auto fr_alpha = [&](const pica::Combiner& c, const float q[4], const float view[3]) {
      const float up[3] = {0, 0, 0};
      float primary[4], secondary[4];
      pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                             c.lit_fr_lut, q, view, up, primary, secondary);
      CHECK(secondary[3] == 1.0f);
      return primary[3];
    };
    const float k = sqrtf(0.9f);
    const float qz[4] = {0, 0, 1, 0}, q6[4] = {0.3f / k, 0, k, 0};
    const float v34[3] = {0, 3, 4}, vback[3] = {0, -6, -8};
    for (uint32_t sel = 0; sel < 4; ++sel) {
      pica::Gpu g;
      fr_gpu(g, 1, sel, 0, false);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      const float want = sel == 0 ? 0.7589466f : sel == 1 ? 0.9486833f : sel == 2 ? 0.8f : 0.8f;
      const float got = fr_alpha(c, sel == 0 || sel == 3 ? q6 : qz, v34);
      if (fabsf(got - want) > 1e-5f) printf("FR sel %u alpha %.7f want %.7f\n", sel, double(got),
                                             double(want));
      CHECK(fabsf(got - want) <= 1e-5f);
    }
    {
      pica::Gpu g;
      fr_gpu(g, 1, 2, 0, false);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      CHECK(near(fr_alpha(c, qz, v34), 0.8f));
      set(g, 0x1D2, 7u << 12);  // 0.5x
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      CHECK(near(fr_alpha(c, qz, v34), 0.4f));
      set(g, 0x1D2, 1u << 12);  // 2x: 1.6 clamps to 1
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      CHECK(fr_alpha(c, qz, v34) == 1.0f);
      set(g, 0x1D2, 0);
      set(g, 0x1D0, 1u << 13);  // abs off: signed table gives x / 2
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      CHECK(near(fr_alpha(c, qz, v34), 0.4f));
      CHECK(near(fr_alpha(c, qz, vback), 0.6f));
      set(g, 0x1D0, 0);  // abs on: negative gives 0
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      CHECK(fr_alpha(c, qz, vback) == 0.0f);
    }
    // No FR table: FR reads 1.0, not scaled (0.5x, negative input).
    {
      pica::Gpu g;
      fr_gpu(g, 0, 2, 7, false);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs &&
            (c.lit_shape & pica::kLitFresnel) == 0);
      const float up[3] = {0, 0, 0};
      float primary[4], secondary[4];
      pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                             c.lit_fr_lut, qz, vback, up, primary, secondary);
      CHECK(primary[3] == 1.0f && secondary[3] == 1.0f);
    }
    // Positional light under L . N and N . H: X = -view; P = (0, 3, 5); view (0, -3, -4) gives
    // X = (0, 3, 4), L = P - X = (0, 0, 1). L . N = 1; N . H = 0.2 / sqrt(0.4) = 0.31623.
    for (uint32_t sel : {0u, 3u}) {
      pica::Gpu g;
      fr_gpu(g, 1, sel, 0, false);
      set(g, pica::light_reg(2) + 9, 0);
      set(g, pica::light_reg(2) + 4, 0x42000000);
      set(g, pica::light_reg(2) + 5, 0x4500);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs &&
            (c.lit_shape & pica::kLitPositional) != 0);
      const float vp[3] = {0, -3, -4};
      const float got = fr_alpha(c, qz, vp);
      const float want = sel == 3 ? 1.0f : 0.3162278f;
      if (fabsf(got - want) > 1e-5f)
        printf("FR positional sel %u alpha %.7f want %.7f\n", sel, double(got), double(want));
      CHECK(fabsf(got - want) <= 1e-5f);
    }
    // Through combiner_run(): stage 0 RGB Replace of texture 0, alpha Replace of source 1's
    // alpha; the FR value comes out as the result's alpha.
    {
      pica::Gpu g;
      fr_gpu(g, 1, 2, 0, false);
      set(g, 0x0C0, 0x0EE10E33);  // RGB source 3, alpha source 1
      set(g, 0x0C2, 0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
      const float primary[4] = {0, 0, 0, 0};
      const float texel[3][4] = {{0.25f, 0.5f, 0.75f, 0.5f}, {}, {}};
      const float up[3] = {0, 0, 0};
      float lit[4], lit2[4], out[4];
      pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                             c.lit_fr_lut, qz, v34, up, lit, lit2);
      pica::combiner_run(c, primary, texel, out, lit, lit2);
      CHECK(near(out[0], 0.25f) && near(out[1], 0.5f) && near(out[2], 0.75f) &&
            near(out[3], 0.8f));
      CHECK(near(lit[3], 0.8f) && lit2[3] == 1.0f);
    }
    // The selector names the alphas the FR value goes to (1 primary, 2 secondary, 3 both); the
    // other stays 1.0, and only a colour that is read asks for it. Stage 0 Replace of source 1,
    // of source 2, or RGB of source 2 and alpha of source 1; the light's colours all 0, so the
    // secondary colour alone is enough to evaluate the FR input.
    for (uint32_t fresnel : {1u, 2u, 3u}) {
      const struct {
        uint32_t source;
        bool one, two;
      } reads[] = {{0x00010001, true, false}, {0x00020002, false, true},
                   {0x00010002, true, true}};
      for (const auto& r : reads) {
        for (uint32_t sel : {2u, 3u}) {
          pica::Gpu g;
          fr_gpu(g, 1, sel, 0, false);
          set(g, 0x1C3, kConfig0 | fresnel << 2 | 1u << 4);
          set(g, pica::light_reg(2), 0);
          set(g, pica::light_reg(2) + 1, 0);
          set(g, 0x0C0, r.source);
          set(g, 0x0C2, 0);
          pica::Combiner c;
          const uint32_t got = pica::combiner_config(g, &c);
          if (got != pica::kNumRegs)
            printf("FR %u: 0x%03X %s\n", fresnel, got, c.stop_why ? c.stop_why : "-");
          CHECK(got == pica::kNumRegs && c.lit);
          const bool one = r.one && (fresnel & 1) != 0, two = r.two && (fresnel & 2) != 0;
          CHECK(((c.lit_shape & pica::kLitFresnel) != 0) == one);
          CHECK(((c.lit_shape & pica::kLitFrSecondary) != 0) == two);
          CHECK(pica::lit_needs_quat(c.lit_shape) == (one || two));
          // The light's vector is held only where the input reads it (L . N) for some alpha.
          CHECK((c.lit_light[1][3] != 0) == ((one || two) && sel == 3));
          const float up[3] = {0, 0, 0};
          float lit[4], lit2[4];
          pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                                 c.lit_fr_lut, q6, v34, up, lit, lit2);
          // N . V of q6's normal (0.6, 0, 0.8) with V^ (0, 0.6, 0.8): 0.64; L . N: 0.8.
          const float fr = sel == 2 ? 0.64f : 0.8f;
          CHECK(near(lit[3], one ? fr : 1.0f));
          CHECK(near(lit2[3], two ? fr : 1.0f));
        }
      }
      // No FR table in the configuration: both alphas 1.0.
      pica::Gpu g;
      fr_gpu(g, 0, 2, 7, false);
      set(g, 0x1C3, kConfig0 | fresnel << 2);
      set(g, 0x0C0, 0x00010002);
      set(g, 0x0C2, 0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit &&
            !pica::lit_fresnel(c.lit_shape));
    }
  }
  // Lighting on, no stage reading source 1 or 2 (the Hylia lab's draws): nothing is checked, so
  // registers that would stop change nothing.
  {
    pica::Gpu g;
    base(g);
    set(g, 0x0C0, 0x0E300E30);
    set(g, 0x1C3, 0);
    set(g, pica::light_reg(2) + 2, 0x0FF3FCFF);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.stop_why == nullptr && !c.lit);
  }
  // Lights 6 and 7 (the permutation's IDs above 5): each per-light check covers them too.
  // NUM_LIGHTS 1, PERMUTATION 0x76; one register changed per case, its stop and reason.
  {
    const uint32_t kL6 = pica::light_reg(6), kL7 = pica::light_reg(7);
    const struct {
      uint32_t reg, value, want;
      const char* why;
    } high[] = {
        {0, 0, pica::kNumRegs, kPrimary},
        {kL7 + 2, 1, pica::kNumRegs, kPrimary},
        {kL7 + 2, 1u << 9, kL7 + 2, kUnlisted},
        {kL6 + 2, 1u << 10, pica::kNumRegs, kPrimary},
        {kL6 + 9, 3, kL6 + 9, kTwoSided},
        {kL7 + 9, 5, pica::kNumRegs, kPrimary},
        {kL7 + 3, 0x05A2208D | 1u << 8, kL7 + 3, kUnlisted},
        {0x1C4, kConfig1 & ~(1u << 7), 0x1C4, kLightShadow},
        {0x1C4, kConfig1 & ~(1u << 14), 0x1C4, kSpot},
        {0x1C4, kConfig1 & ~(1u << 15), 0x1C4, kSpot},
        {0x1C4, kConfig1 & ~(1u << 31), 0x1C4, kAtten},
    };
    for (uint32_t n = 0; n < sizeof high / sizeof *high; ++n) {
      pica::Gpu g;
      base(g);
      set(g, 0x1D9, 0x76);
      if (high[n].reg != 0) set(g, high[n].reg, high[n].value);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      const bool ok = got == high[n].want &&
                      (high[n].why == nullptr
                           ? c.stop_why == nullptr
                           : c.stop_why != nullptr && strcmp(c.stop_why, high[n].why) == 0);
      if (!ok) printf("light 6/7 case %u: 0x%03X %s\n", n, got, c.stop_why ? c.stop_why : "-");
      CHECK(ok);
    }
  }
  // Distance attenuation and positional lights (lighting_setup()): light 2 alone, diffuse and
  // ambient set. Bias and scale are float1.7.12: 1.5 is 0x3F800 (exponent 63, mantissa 0x800),
  // -0.25 is 0xBD000.
  {
    auto point = [](pica::Gpu& g, uint32_t config1) {
      base(g);
      set(g, 0x1C2, 0);
      set(g, 0x1D9, 2);
      const uint32_t b = pica::light_reg(2);
      set(g, b, 0);
      set(g, b + 2, 0x0FF3FCFF);
      set(g, b + 9, 0);
      set(g, b + 4, 0x42000000);  // Y 3.0
      set(g, b + 10, 0x3F800);
      set(g, b + 11, 0xBD000);
      set(g, 0x1C4, config1);
      set(g, 0x1C5, 18u << 8);  // DA2, entry 0
      set(g, 0x1C8, 0x123456);
    };
    const uint32_t on = kConfig1 & ~(1u << 26);
    const float amb[3] = {0x5A / 255.0f, 0x88 / 255.0f, 0x8D / 255.0f};
    for (const bool att : {true, false}) {
      pica::Gpu g;
      point(g, att ? on : kConfig1);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != pica::kNumRegs) printf("point %d: 0x%03X %s\n", att, got, c.stop_why ? c.stop_why : "-");
      CHECK(got == pica::kNumRegs && c.lit);
      CHECK((c.lit_shape & pica::kLitPoint) != 0 && pica::lit_needs_view(c.lit_shape));
      CHECK(c.lit_light[0][1] == 3 && c.lit_light[0][3] == 1 && c.lit_light[1][3] == 1);
      CHECK(c.lit_atten[0][2] == (att ? 1.0f : 0.0f));
      if (att) {
        CHECK(c.lit_atten[0][0] == 1.5f && c.lit_atten[0][1] == -0.25f);
        CHECK(c.lit_da_lut[0] == float(0x123456));
        // The attenuated light's ambient is added per fragment, not to the constant part.
        CHECK(c.lit_atten[1][0] == amb[0] && c.lit_atten[1][1] == amb[1] &&
              c.lit_atten[1][2] == amb[2]);
        CHECK(c.lit_primary[0] == 0x10 / 255.0f);
      } else {
        CHECK(c.lit_atten[1][0] == 0 && c.lit_primary[0] > 0x60 / 255.0f);
      }
    }
    // Attenuation whose light has only an ambient colour: the light is still evaluated.
    {
      pica::Gpu g;
      point(g, on);
      set(g, pica::light_reg(2) + 2, 0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && (c.lit_shape & pica::kLitPoint) &&
            c.lit_light[1][3] == 1);
    }
    // What stops: bits above 19, an exponent of 127.
    const struct {
      uint32_t reg, value;
      const char* why;
    } bad[] = {
        {pica::light_reg(2) + 10, 1u << 20, kUnlisted},
        {pica::light_reg(2) + 11, 0x8003F000, kUnlisted},
        {pica::light_reg(2) + 10, 0x7F000, "is infinite or NaN"},
        {pica::light_reg(2) + 11, 0xFF001, "is infinite or NaN"},
    };
    for (const auto& t : bad) {
      pica::Gpu g;
      point(g, on);
      set(g, t.reg, t.value);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == t.reg && c.stop_why != nullptr &&
            strcmp(c.stop_why, t.why) == 0);
    }
    // Two attenuated lights: one table serves both only while DA2 and DA5 hold the same words.
    {
      pica::Gpu g;
      point(g, on & ~(1u << 29));
      set(g, 0x1C2, 1);
      set(g, 0x1D9, 0x52);
      set(g, pica::light_reg(5) + 9, 0);
      set(g, 0x1C5, 21u << 8);
      set(g, 0x1C8, 0x123456);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
      set(g, 0x1C5, 21u << 8 | 200);
      set(g, 0x1C8, 1);
      CHECK(pica::combiner_config(g, &c) == 0x1C4 && c.stop_why != nullptr &&
            strcmp(c.stop_why,
                   "enables distance attenuation with tables that differ between lights: not "
                   "implemented") == 0);
    }
    // A light whose vector only Fresnel reads, its colours 0: attenuation on changes neither
    // the shape nor what the program is given.
    {
      uint32_t shape[2];
      for (int att = 0; att < 2; ++att) {
        pica::Gpu g;
        point(g, att ? on & ~(1u << 19) : kConfig1 & ~(1u << 19));
        for (uint32_t k = 0; k < 4; ++k) set(g, pica::light_reg(2) + k, 0);
        set(g, 0x1C3, kConfig0 | 1u << 2 | 1u << 4);
        set(g, 0x1D1, 0);
        pica::Combiner c;
        const uint32_t got = pica::combiner_config(g, &c);
        if (got != pica::kNumRegs)
          printf("FR point %d: 0x%03X %s\n", att, got, c.stop_why ? c.stop_why : "-");
        CHECK(got == pica::kNumRegs && c.lit && c.lit_atten[0][2] == 0);
        shape[att] = c.lit_shape;
      }
      CHECK(shape[0] == shape[1] && (shape[0] & pica::kLitPositional) != 0 &&
            (shape[0] & pica::kLitPoint) == 0);
    }
  }
  // The two enable registers neither on nor off: the stage, with no reason (as before); values
  // other than the pages' 0 and 1 included (ENABLE0 3, ENABLE1 2). ENABLE1 1 is
  // lighting off whatever ENABLE0 holds: source 1 reads (0, 0, 0, 0), no stop.
  const uint32_t neither[4][2] = {{0x1C6, 1}, {0x08F, 0}, {0x1C6, 2}, {0x08F, 3}};
  for (uint32_t n = 0; n < 4; ++n) {
    pica::Gpu g;
    base(g);
    set(g, neither[n][0], neither[n][1]);
    CHECK(!pica::lighting_on(g));
    pica::Combiner c;
    if (n == 0)
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && !c.lit &&
            (c.zeros >> pica::kSrcFragPrimary & 1));
    else
      CHECK(pica::combiner_config(g, &c) == 0x0C0 && c.stop_why == nullptr);
  }
  return pass("lighting");
}
