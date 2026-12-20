// The texture combiner (runtime/pica/combiner.h) on register values we wrote: the
// six stages decoded, what stops and at which register, the reference evaluator's results
// worked out by hand for each combine mode, operand, scale and the chain of stages, the colour's
// place in the vertex shader's output map and what the GLSL needs from it, and the fragment
// operations a draw may pass.
#include <math.h>

#include "combiner.h"
#include "pica_test.h"
#include "vsh_test.h"

namespace {

void set(pica::Gpu& g, uint32_t id, uint32_t value) {
  const uint32_t w[] = {value, hdr(id, 0xF, 0, false)};
  g.submit(w, 2);
}

// Stage i: SOURCE, OPERAND, COMBINER, COLOR, SCALE. TEXUNIT_CONFIG (0x080) 0x407 enables
// texture units 0-3, so that sources 3-5 read their texel and source 6 stops as before; the
// cases of a unit that is off write 0x080 after.
void stage(pica::Gpu& g, uint32_t i, uint32_t src, uint32_t op, uint32_t comb, uint32_t colour,
           uint32_t scale) {
  const uint32_t b = pica::texenv_reg(i), v[5] = {src, op, comb, colour, scale};
  set(g, 0x080, 0x407);
  for (uint32_t k = 0; k < 5; ++k) set(g, b + k, v[k]);
}

// Stages `from`-5 pass the previous stage's result on: every source previous (0x0FFF0FFF),
// Replace, 1x.
void pass_on(pica::Gpu& g, uint32_t from) {
  for (uint32_t i = from; i < 6; ++i) stage(g, i, 0x0FFF0FFF, 0, 0, 0, 0);
}

bool near(float got, float want) { return fabsf(got - want) <= 1e-6f; }
bool rgba_is(const float* o, float r, float g, float b, float a) {
  if (near(o[0], r) && near(o[1], g) && near(o[2], b) && near(o[3], a)) return true;
  printf("got %.7f %.7f %.7f %.7f\n", o[0], o[1], o[2], o[3]);
  return false;
}

const float kPrimary[4] = {0.5f, 0.25f, 1.5f, -0.5f};  // clamped to 0.5, 0.25, 1, 0
const float kTexel[3][4] = {{0.1f, 0.2f, 0.3f, 0.4f}, {0.9f, 0.7f, 0.5f, 0.3f}, {1, 0, 0.5f, 1}};
constexpr uint32_t kConst = 0xCC996633;  // R 0x33, G 0x66, B 0x99, A 0xCC: 0.2, 0.4, 0.6, 0.8

// One stage 0 of (sources, operands, combiner, scale) with the constant kConst, the rest passing
// it on; its result for kPrimary and kTexel.
const float* run(uint32_t src, uint32_t op, uint32_t comb, uint32_t scale) {
  static float out[4];
  pica::Gpu g;
  stage(g, 0, src, op, comb, kConst, scale);
  pass_on(g, 1);
  pica::Combiner c;
  CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
  pica::combiner_run(c, kPrimary, kTexel, out);
  return out;
}

}  // namespace

int main() {
  // Decoding: stage 1 RGB "multiply then add" of texture 2, texture 1 and previous, alpha Replace
  // of previous; its unread alpha source 1 is the fragment primary colour (lighting), which only
  // stops when read. Operands, scale, the constant as 0..1.
  {
    pica::Gpu g;
    stage(g, 0, 0x0E300E30, 0x00000000, 0x00010001, 0x80FF0040, 0x00000001);
    stage(g, 1, 0x0E1F0F45, 0x00102301, 0x00000008, 0, 0x00020000);
    pass_on(g, 2);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    const pica::TevStage& s = c.stage[1];
    CHECK(s.src[0][0] == 5 && s.src[0][1] == 4 && s.src[0][2] == 15);
    CHECK(s.src[1][0] == 15 && s.src[1][1] == 1 && s.src[1][2] == 14);
    CHECK(s.op[0][0] == 1 && s.op[0][1] == 0 && s.op[0][2] == 3);
    CHECK(s.op[1][0] == 2 && s.op[1][1] == 0 && s.op[1][2] == 1);
    CHECK(s.combine[0] == 8 && s.combine[1] == 0 && s.scale[0] == 1 && s.scale[1] == 4);
    CHECK(c.stage[0].scale[0] == 2 && c.stage[0].scale[1] == 1 && c.stage[0].combine[1] == 1);
    CHECK(c.sources == (1u << 0 | 1u << 3 | 1u << 4 | 1u << 5 | 1u << 15));
    CHECK(c.constant[0][0] == 64 / 255.0f && c.constant[0][1] == 0 && c.constant[0][2] == 1 &&
          c.constant[0][3] == 128 / 255.0f);
  }

  // What stops, at the register of the first stage that selects it.
  {
    struct Case {
      uint32_t stage, reg, value, want;
    } cases[] = {
        {0, 0, 0x1EE00EE0, 0x0C0},  // a SOURCE bit the page does not list
        {0, 0, 0x0EE007E0, 0x0C0},  // source 7, not listed (even where Replace does not read it)
        {2, 1, 0x00008000, 0x0D1},  // an OPERAND bit not listed
        {0, 1, 0x00000006, 0x0C1},  // RGB operand 6, not listed
        {1, 2, 0x00000010, 0x0CA},  // a COMBINER bit not listed
        {0, 2, 0x00000007, 0x0C2},  // Dot3 RGBA
        {2, 2, 0x00070000, 0x0D2},  // Dot3 RGBA on the alpha half
        {1, 2, 0x00060000, 0x0CA},  // Dot3 RGB on the alpha half: no meaning known
        {5, 2, 0x0000000A, 0x0FA},  // combine 10, not listed
        {0, 4, 0x00000004, 0x0C4},  // a SCALE bit not listed
        {4, 4, 0x00030000, 0x0F4},  // scale 3 ("3=?", gbatek)
        {0, 0, 0x0EE00EE1, 0x0C0},  // the fragment primary colour read (lighting)
        {0, 0, 0x0EE20EE0, 0x0C0},  // the fragment secondary colour read
        {3, 0, 0x0FF60FFF, 0x0D8},  // texture 3 read
        {0, 0, 0x0EED0EE0, 0x0C0},  // the previous buffer read by the first stage
    };
    for (const Case& k : cases) {
      pica::Gpu g;
      stage(g, 0, 0x0EE00EE0, 0, 0, 0, 0);
      pass_on(g, 1);
      set(g, pica::texenv_reg(k.stage) + k.reg, k.value);
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      if (got != k.want) printf("stage %u +%u = 0x%08X: 0x%03X\n", k.stage, k.reg, k.value, got);
      CHECK(got == k.want);
    }
    // The same sources where the combine does not read them: no stop.
    pica::Gpu g;
    stage(g, 0, 0x0D200D10, 0, 0, 0, 0);
    stage(g, 1, 0x0D6F0D6F, 0, 0, 0, 0);
    pass_on(g, 2);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.sources == (1u | 1u << 15));
  }

  // Source 15 (Previous) in stage 0 reads source value 3 (texture 0), in both halves and with
  // that half's operand (3dbrew: "Using Previous (15) as a source in the first TEV stage returns
  // the value of source 3", read as source value 3; measured in Azahar: stage 0 alpha Replace
  // of Previous with texture 0 on equals texture 0's alpha; with unit 0 off it reads (0, 0, 0,
  // 0) like source 3 by the disabled-texture assumption in runtime/pica/combiner.h, not
  // measured). ASSUMPTION: the RGB half follows the same rule as the alpha half measured here;
  // flips if a 3DS frame with Previous in stage 0's RGB differs from Azahar's.
  {
    // Alpha Replace of Previous, RGB Replace of the constant 0xFF8040E0 (R E0, G 40, B 80, A
    // FF), source 15 first, then source 14: the texture's alpha.
    pica::Gpu g;
    stage(g, 0, 0x0EEF0EEE, 0, 0, 0xFF8040E0, 0);
    pass_on(g, 1);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    CHECK(c.stage[0].src[1][0] == pica::kSrcTexture0 &&
          (c.sources >> pica::kSrcTexture0 & 1) != 0);
    float out[4];
    pica::combiner_run(c, kPrimary, kTexel, out);
    CHECK(rgba_is(out, 0xE0 / 255.0f, 0x40 / 255.0f, 0x80 / 255.0f, kTexel[0][3]));
    // The same source in the alpha operand's one-minus form.
    stage(g, 0, 0x0EEF0EEE, 0x00001000, 0, 0xFF8040E0, 0);
    pass_on(g, 1);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    pica::combiner_run(c, kPrimary, kTexel, out);
    CHECK(rgba_is(out, 0xE0 / 255.0f, 0x40 / 255.0f, 0x80 / 255.0f, 1 - kTexel[0][3]));
    // Both halves Previous, texture unit 0 off: (0, 0, 0, 0), not a stop.
    pica::Gpu h;
    stage(h, 0, 0x0FFF0FFF, 0, 0, 0, 0);
    pass_on(h, 1);
    set(h, 0x080, 0);
    CHECK(pica::combiner_config(h, &c) == pica::kNumRegs);
    CHECK((c.sources >> pica::kSrcTexture0 & 1) == 0 &&
          (c.zeros >> pica::kSrcTexture0 & 1) != 0);
    pica::combiner_run(c, kPrimary, kTexel, out);
    CHECK(rgba_is(out, 0, 0, 0, 0));
    // RGB Modulate of Previous and the constant kConst (R 33, G 66, B 99, A CC), alpha Replace
    // of the constant: texture 0's colour times the constant.
    pica::Gpu m;
    stage(m, 0, 0x0EEE0EEF, 0, 0x00000001, kConst, 0);
    pass_on(m, 1);
    CHECK(pica::combiner_config(m, &c) == pica::kNumRegs);
    pica::combiner_run(c, kPrimary, kTexel, out);
    CHECK(rgba_is(out, kTexel[0][0] * (0x33 / 255.0f), kTexel[0][1] * (0x66 / 255.0f),
                  kTexel[0][2] * (0x99 / 255.0f), 0xCC / 255.0f));
  }

  // With lighting off (LIGHTING_ENABLE1, 0x1C6, = 1, whatever 0x08F holds) sources 1 and 2 are
  // (0, 0, 0, 0), alpha included. Stage 0 the constant kConst (0.2, 0.4, 0.6, 0.8); stage 1 RGB
  // Replace of previous, alpha Modulate(previous, source 1): by hand (0.2, 0.4, 0.6, 0.8 x 0) =
  // (0.2, 0.4, 0.6, 0).
  {
    auto off = [](pica::Gpu& g, uint32_t en0) {
      set(g, 0x08F, en0);
      set(g, 0x1C6, 1);
      stage(g, 0, 0x0EEE0EEE, 0, 0, kConst, 0);
      stage(g, 1, 0x0E1F0E1F, 0, 0x00010000, 0, 0);
      pass_on(g, 2);
    };
    float out[4];
    for (uint32_t en0 = 0; en0 < 2; ++en0) {
      pica::Gpu g;
      off(g, en0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && !c.lit && !c.unknown_alpha &&
            !c.unknown_rgb && c.zeros == 1u << pica::kSrcFragPrimary &&
            !(c.sources >> pica::kSrcFragPrimary & 1));
      pica::combiner_run(c, kPrimary, kTexel, out);
      CHECK(rgba_is(out, 0.2f, 0.4f, 0.6f, 0));
    }
    // Source 2's alpha too: stage 1 alpha Add(previous, source 2) = 0.8 + 0 = 0.8; RGB
    // Add(previous, source 2) = 0.2, 0.4, 0.6 (its colour channels 0 as well).
    {
      pica::Gpu g;
      off(g, 0);
      stage(g, 1, 0x0E2F0E2F, 0, 0x00020002, 0, 0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs &&
            c.zeros == 1u << pica::kSrcFragSecondary);
      pica::combiner_run(c, kPrimary, kTexel, out);
      CHECK(rgba_is(out, 0.2f, 0.4f, 0.6f, 0.8f));
      // RGB Replace of one minus source 2's alpha (operand 3): 1 - 0 = 1 in each channel; alpha
      // Replace of previous, 0.8.
      stage(g, 1, 0x0E2F0EF2, 0x003, 0, 0, 0);
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      pica::combiner_run(c, kPrimary, kTexel, out);
      CHECK(rgba_is(out, 1, 1, 1, 0.8f));
    }
    // A recorded draw: stage 0 Modulate(primary, texture 0), RGB 2x; stage 1 RGB
    // Multiply-add(texture 1, constant's alpha 0, previous),
    // alpha Replace of previous; stage 2 RGB Replace of previous, alpha Modulate(previous,
    // source 1). By hand: RGB 2 x (0.5 x 0.1, 0.25 x 0.2, 1 x 0.3) = (0.1, 0.1, 0.6); alpha
    // primary 0 x 0.4 x 0 = 0, and with the primary's alpha 1 still 0.4 x 0 = 0.
    {
      pica::Gpu g;
      set(g, 0x1C6, 1);
      stage(g, 0, 0x0E300E30, 0, 0x00010001, 0xFF000000, 0x00000001);
      stage(g, 1, 0x0E1F0FE4, 0x00000020, 0x00000008, 0x00FFFFFF, 0);
      stage(g, 2, 0x0E1F0E1F, 0, 0x00010000, 0x19000000, 0);
      pass_on(g, 3);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      pica::combiner_run(c, kPrimary, kTexel, out);
      CHECK(rgba_is(out, 0.1f, 0.1f, 0.6f, 0));
      const float opaque[4] = {0.5f, 0.25f, 1, 1};
      pica::combiner_run(c, opaque, kTexel, out);
      CHECK(rgba_is(out, 0.1f, 0.1f, 0.6f, 0));
    }
    // The registers saying neither on nor off: 0x1C6 with a bit the page does not list (3), or
    // 0x1C6 0 with 0x08F 0: the stage stops as before.
    const uint32_t neither[][2] = {{0, 3}, {1, 3}, {0, 0}};
    for (const auto& e : neither) {
      pica::Gpu h;
      off(h, e[0]);
      set(h, 0x1C6, e[1]);
      pica::Combiner c;
      CHECK(pica::combiner_config(h, &c) == 0x0C8);
    }
    // Lighting on ({1, 0}) with the lighting registers never written: CONFIG0's bits 8-11 are
    // not the page's "0x4", so it stops there by name (lighting.h).
    pica::Gpu h;
    off(h, 1);
    set(h, 0x1C6, 0);
    pica::Combiner c;
    CHECK(pica::combiner_config(h, &c) == 0x1C3 && c.stop_why != nullptr);
  }

  // A texture source of a unit that is off is (0, 0, 0, 0), alpha included, and the unit is not
  // read (not in Combiner::sources): units 0-2 off by TEXUNIT_CONFIG (0x080) bits 0-2, unit 0
  // also by its type 5 (0x083 bits 28-30), texture 3 by bit 10. Stage 0 RGB Add(texture n,
  // constant), alpha Add(texture n, constant): enabled, kTexel[n] + (0.2, 0.4, 0.6, 0.8) clamped;
  // off, the constant alone.
  {
    struct Case {
      uint32_t src, unit_config, type0;
      float want[4];
      bool read;
    } cases[] = {
        {3, 0x407, 0, {0.3f, 0.6f, 0.9f, 1}, true},       // texture 0 on
        {3, 0x406, 0, {0.2f, 0.4f, 0.6f, 0.8f}, false},   // texture 0 off
        {3, 0x407, 5u << 28, {0.2f, 0.4f, 0.6f, 0.8f}, false},  // on, but its type 5 "Disabled"
        {3, 0x407, 4u << 28, {0.3f, 0.6f, 0.9f, 1}, true},  // type 4: read as before
        {4, 0x407, 0, {1, 1, 1, 1}, true},                 // texture 1 on
        {4, 0x405, 0, {0.2f, 0.4f, 0.6f, 0.8f}, false},   // texture 1 off
        {5, 0x407, 0, {1, 0.4f, 1, 1}, true},             // texture 2 on
        {5, 0x403, 5u << 28, {0.2f, 0.4f, 0.6f, 0.8f}, false},  // texture 2 off (type 5: unit 0's)
        {6, 0x007, 0, {0.2f, 0.4f, 0.6f, 0.8f}, false},   // texture 3 off
    };
    for (const Case& k : cases) {
      pica::Gpu g;
      stage(g, 0, (0x0EE0 | k.src) << 16 | 0x0EE0 | k.src, 0, 0x00020002, kConst, 0);
      pass_on(g, 1);
      set(g, 0x080, k.unit_config);
      set(g, 0x083, k.type0);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      const bool read = (c.sources >> k.src & 1) != 0, zero = (c.zeros >> k.src & 1) != 0;
      if (read != k.read || zero == k.read)
        printf("source %u: read %d zero %d\n", k.src, read, zero);
      CHECK(read == k.read && zero != k.read);
      float out[4];
      pica::combiner_run(c, kPrimary, kTexel, out);
      CHECK(rgba_is(out, k.want[0], k.want[1], k.want[2], k.want[3]));
    }
    // Texture 3 enabled: still a stop at the stage (no procedural texture here).
    pica::Gpu g;
    stage(g, 0, 0x0E6E0E6E, 0, 0x00020002, kConst, 0);
    pass_on(g, 1);
    set(g, 0x080, 0x400);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == 0x0C0);
    // Only type 5 is "Disabled" (saved 3dbrew GPUREG_TEXUNITi_PARAM). Unit 0 on with type 6 or 7
    // (on no page) is read, not (0, 0, 0, 0), so that its unit is sampled and
    // texunit_config() stops at TEXUNIT0_PARAM (0x083).
    for (uint32_t type = 6; type <= 7; ++type) {
      pica::Gpu h;
      stage(h, 0, 0x0EE30EE3, 0, 0x00020002, kConst, 0);
      pass_on(h, 1);
      set(h, 0x080, 0x407);
      set(h, 0x083, type << 28);
      pica::Combiner d;
      CHECK(pica::combiner_config(h, &d) == pica::kNumRegs);
      CHECK((d.sources >> 3 & 1) != 0 && (d.zeros >> 3 & 1) == 0);
    }
  }

  // The combine modes (GL ES 1.1's table; modes 8 and 9), sources 0 primary, 3 texture 0, 14
  // constant: constant 0.2, 0.4, 0.6, 0.8; texture 0 0.1, 0.2, 0.3, 0.4; primary 0.5, 0.25, 1, 0.
  CHECK(rgba_is(run(0x0EE00EE0, 0, 0, 0), 0.5f, 0.25f, 1, 0));                  // Replace
  CHECK(rgba_is(run(0x0E0E0E0E, 0, 0x00010001, 0), 0.1f, 0.1f, 0.6f, 0));       // Modulate
  CHECK(rgba_is(run(0x0E3E0E3E, 0, 0x00020002, 0x1), 0.6f, 1, 1, 1));            // Add, 2x RGB
  CHECK(rgba_is(run(0x0E3E0E3E, 0, 0x00030003, 0), 0, 0.1f, 0.4f, 0.7f));       // Add signed
  CHECK(rgba_is(run(0x003E003E, 0, 0x00040004, 0),                               // Interpolate
                0.2f * 0.5f + 0.1f * 0.5f, 0.4f * 0.25f + 0.2f * 0.75f, 0.6f, 0.4f));
  CHECK(rgba_is(run(0x0EE30EE3, 0, 0x00050005, 0), 0, 0, 0, 0));                 // Subtract
  CHECK(rgba_is(run(0x0E3E0E3E, 0, 0x00050005, 0), 0.1f, 0.2f, 0.3f, 0.4f));
  CHECK(rgba_is(run(0x003E003E, 0, 0x00080008, 0), 0.52f, 0.33f, 1, 0.32f));     // Multiply, add
  CHECK(rgba_is(run(0x003E003E, 0, 0x00090009, 0), 0.15f, 0.15f, 0.9f, 0));      // Add, multiply
  CHECK(rgba_is(run(0x0E3E0E3E, 0, 0x00090009, 0), 0.3f * 0.2f, 0.6f * 0.4f, 0.9f * 0.6f, 0.8f));
  // Scale 4 on alpha alone: 0.8 * 0.4 * 4 = 1.28, clamped.
  CHECK(rgba_is(run(0x0E3E0E3E, 0, 0x00010001, 0x20000), 0.02f, 0.08f, 0.18f, 1));

  // Dot3 RGB (6) of texture 0 and the constant, alpha Replace of the constant: R = G = B =
  // 4 x sum (a - 0.5)(b - 0.5) clamped to 0..1, then the RGB scale and the clamp; the alpha its
  // own half's. {texture 0 RGB, constant RGB, RGB scale field, the 8-bit result}.
  {
    const uint32_t rows[][4] = {
        {0x808080, 0x808080, 0, 0x00}, {0xFFFFFF, 0x808080, 0, 0x03},
        {0x7F7F7F, 0x808080, 0, 0x00}, {0xFFFFFF, 0xFFFFFF, 0, 0xFF},
        {0x000000, 0x000000, 0, 0xFF}, {0xFFFFFF, 0x000000, 0, 0x00},
        {0xFF8080, 0xC08080, 0, 0x81},  // the integer form gives 0x80 (the ASSUMPTION)
        {0xC08080, 0xC08080, 0, 0x41}, {0xA08080, 0xFF8080, 0, 0x41},
        {0xFF8080, 0x818080, 0, 0x03}, {0x008080, 0x7F8080, 0, 0x01},
        {0xFFFF80, 0xFF0080, 0, 0x00},  // the integer form gives 0x01
        {0xFF8080, 0xFF8080, 0, 0xFF},
        {0xFF8080, 0xC08080, 1, 0xFF}, {0xC08080, 0xC08080, 2, 0xFF},  // 2x, 4x clamped
        {0xFFFFFF, 0x808080, 1, 0x06}, {0xFFFFFF, 0x808080, 2, 0x0C}};
    for (const auto& r : rows) {
      pica::Gpu g;
      // Texture 0's RGB is the row's (R in bits 16-23 here), its alpha 0.3; the constant's alpha
      // 0x66; alpha scale 2x.
      stage(g, 0, 0x000E00E3, 0, 0x00000006,
            0x66000000 | (r[1] & 0xFF) << 16 | (r[1] >> 8 & 0xFF) << 8 | r[1] >> 16,
            r[2] | 0x10000);
      pass_on(g, 1);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.stage[0].combine[0] == 6);
      CHECK(c.sources == (1u << 3 | 1u << 14 | 1u << 15));  // 15: stages 1-5
      const float tex[3][4] = {
          {float(r[0] >> 16) / 255, float(r[0] >> 8 & 0xFF) / 255, float(r[0] & 0xFF) / 255, 0.3f},
          {0, 0, 0, 0},
          {0, 0, 0, 0}};
      float out[4];
      pica::combiner_run(c, kPrimary, tex, out);
      const int got = int(out[0] * 255 + 0.5f);
      if (got != int(r[3]) || out[1] != out[0] || out[2] != out[0])
        printf("dot3 %06X . %06X scale %u: %f %f %f, want 0x%02X\n", r[0], r[1], r[2],
               double(out[0]), double(out[1]), double(out[2]), r[3]);
      CHECK(got == int(r[3]) && out[1] == out[0] && out[2] == out[0]);
      CHECK(near(out[3], 0.8f));  // 0x66 / 255 x 2
    }
    // The operands apply before the dot: one minus texture 0 (FF 80 80 becomes 00 7F 7F) with
    // 00 80 80 is near 1 (without the operand it is below 0); the constant's alpha 0xC0
    // replicated on R, G, B with texture 0 A0 A0 A0.
    {
      pica::Gpu g;
      stage(g, 0, 0x000E00E3, 0x00000001, 0x00000006, 0x40808000, 0);
      pass_on(g, 1);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      const float tex[3][4] = {{1, 128 / 255.0f, 128 / 255.0f, 1}, {}, {}};
      float out[4];
      pica::combiner_run(c, kPrimary, tex, out);
      const float d = 4 * (0.25f + 2 * (127 / 255.0f - 0.5f) * (128 / 255.0f - 0.5f));
      CHECK(rgba_is(out, d, d, d, 0x40 / 255.0f));
      pica::Gpu h;
      stage(h, 0, 0x000E00E3, 0x00000020, 0x00000006, 0xC0000000, 0);
      pass_on(h, 1);
      CHECK(pica::combiner_config(h, &c) == pica::kNumRegs);
      const float grey[3][4] = {{160 / 255.0f, 160 / 255.0f, 160 / 255.0f, 1}, {}, {}};
      pica::combiner_run(c, kPrimary, grey, out);
      const float e = 12 * (160 / 255.0f - 0.5f) * (192 / 255.0f - 0.5f);
      CHECK(rgba_is(out, e, e, e, 0xC0 / 255.0f));
    }
  }

  // The operands, on the constant: RGB 2 alpha, 3 one minus alpha, 5 one minus red, 8 green,
  // 13 one minus blue; alpha 1 one minus alpha, 2 red, 7 one minus blue.
  CHECK(rgba_is(run(0x0EEE0EEE, 0x00000002, 0, 0), 0.8f, 0.8f, 0.8f, 0.8f));
  CHECK(rgba_is(run(0x0EEE0EEE, 0x00001003, 0, 0), 0.2f, 0.2f, 0.2f, 0.2f));
  CHECK(rgba_is(run(0x0EEE0EEE, 0x00002005, 0, 0), 0.8f, 0.8f, 0.8f, 0.2f));
  CHECK(rgba_is(run(0x0EEE0EEE, 0x00007008, 0, 0), 0.4f, 0.4f, 0.4f, 0.4f));
  CHECK(rgba_is(run(0x0EEE0EEE, 0x0000000D, 0, 0), 0.4f, 0.4f, 0.4f, 0.8f));
  // Modulate: RGB constant x (one minus primary), alpha (one minus primary alpha) x texture 0's.
  CHECK(rgba_is(run(0x0E300E0E, 0x00001010, 0x00010001, 0), 0.1f, 0.3f, 0, 0.4f));

  // The chain: stage 0 primary x texture 1, stage 1 previous + constant 1 (0.1 each), stage 2
  // one minus previous (RGB) and previous's alpha, stages 3-5 passing on.
  {
    pica::Gpu g;
    stage(g, 0, 0x0E400E40, 0, 0x00010001, 0, 0);
    stage(g, 1, 0x0EEF0EEF, 0, 0x00020002, 0x1A1A1A1A, 0);
    stage(g, 2, 0x0FFF0FFF, 0x00000001, 0, 0, 0);
    pass_on(g, 3);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    float out[4];
    pica::combiner_run(c, kPrimary, kTexel, out);
    const float k = 26 / 255.0f;
    CHECK(rgba_is(out, 1 - (0.45f + k), 1 - (0.175f + k), 1 - (0.5f + k), k));
  }

  // the combiner buffer (source 13) in stages 1-5. B(0) is TEXENV_BUFFER_COLOR
  // (0x0FD); TEXENV_UPDATE_BUFFER (0x0E0) bit 8 + k (RGB) or 12 + k (alpha) makes B(k + 1) stage
  // k's result, else B(k + 1) = B(k); B(5) = B(4). Stage i's constant is i + 1 sixteenths per
  // channel (0x11 * (i + 1) / 255 = (i + 1) / 15), each stage Replace of its constant, so a
  // stage's result names the stage; the stage under test reads the buffer.
  {
    // `reader` reads the buffer: RGB Replace of source 13, alpha Replace of source 13.
    auto buffered = [](uint32_t reader, uint32_t update, float out[4]) {
      pica::Gpu g;
      for (uint32_t i = 0; i < 6; ++i)
        stage(g, i, 0x0EEE0EEE, 0, 0, 0x11111111u * (i + 1), 0);
      stage(g, reader, 0x0EED0EED, 0, 0, 0, 0);
      pass_on(g, reader + 1);
      set(g, 0x0E0, update);
      set(g, 0x0FD, 0x40302010);  // R 0x10, G 0x20, B 0x30, A 0x40
      pica::Combiner c;
      const uint32_t got = pica::combiner_config(g, &c);
      CHECK(got == pica::kNumRegs);
      pica::combiner_run(c, kPrimary, kTexel, out);
      return c;
    };
    const float b0[4] = {0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f};
    float out[4];
    // No input bit: every stage reads B(0), the buffer colour.
    pica::Combiner c = buffered(1, 0, out);
    CHECK(rgba_is(out, b0[0], b0[1], b0[2], b0[3]));
    CHECK(c.buffer_input[0] == 0 && c.buffer_input[1] == 0 && c.buffer_colour[2] == b0[2]);
    CHECK(c.sources == (1u << pica::kSrcConstant | 1u << pica::kSrcPreviousBuffer |
                        1u << pica::kSrcPrevious));
    buffered(5, 0, out);
    CHECK(rgba_is(out, b0[0], b0[1], b0[2], b0[3]));
    // TexEnv 1's RGB input (bit 8): stage 1 reads stage 0's result (1/15) as RGB, B(0)'s alpha.
    c = buffered(1, 0x100, out);
    CHECK(c.buffer_input[0] == 1 && c.buffer_input[1] == 0);
    CHECK(rgba_is(out, 1 / 15.0f, 1 / 15.0f, 1 / 15.0f, b0[3]));
    // Alpha alone (bit 12).
    c = buffered(1, 0x1000, out);
    CHECK(c.buffer_input[0] == 0 && c.buffer_input[1] == 1);
    CHECK(rgba_is(out, b0[0], b0[1], b0[2], 1 / 15.0f));
    // The buffer lags by one stage: TexEnv 2's input (bits 9, 13) is stage 1's result (2/15),
    // which stage 3 still reads with TexEnv 3's bit clear; with it set, stage 2's (3/15).
    buffered(2, 0x2200, out);
    CHECK(rgba_is(out, 2 / 15.0f, 2 / 15.0f, 2 / 15.0f, 2 / 15.0f));
    buffered(3, 0x2200, out);
    CHECK(rgba_is(out, 2 / 15.0f, 2 / 15.0f, 2 / 15.0f, 2 / 15.0f));
    buffered(3, 0x6600, out);
    CHECK(rgba_is(out, 3 / 15.0f, 3 / 15.0f, 3 / 15.0f, 3 / 15.0f));
    // TexEnv 4's input (bits 11, 15): stage 3's result (4/15), read by stage 4 and by stage 5,
    // which has no bit of its own.
    buffered(4, 0x8800, out);
    CHECK(rgba_is(out, 4 / 15.0f, 4 / 15.0f, 4 / 15.0f, 4 / 15.0f));
    buffered(5, 0x8800, out);
    CHECK(rgba_is(out, 4 / 15.0f, 4 / 15.0f, 4 / 15.0f, 4 / 15.0f));
    // A later bit does not reach back: TexEnv 3's (bit 10) leaves stage 2 reading B(0).
    buffered(2, 0x0400, out);
    CHECK(rgba_is(out, b0[0], b0[1], b0[2], b0[3]));
    // A recorded draw: stage 0 primary x texture 0, 2x RGB;
    // stage 1 RGB texture 0's alpha x texture 1, alpha previous; stage 2 RGB previous + the
    // buffer, alpha previous; TexEnv 1's RGB input set: previous + stage 0's result.
    pica::Gpu g;
    stage(g, 0, 0x0E300E30, 0, 0x00010001, 0, 0x00000001);
    stage(g, 1, 0x0E1F0F43, 0x00000002, 0x00000001, 0, 0);
    stage(g, 2, 0x0E1F0FDF, 0, 0x00000002, 0, 0);
    pass_on(g, 3);
    set(g, 0x0E0, 0x105);  // fog mode 5; bits 0-2 are fog_config()'s
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    pica::combiner_run(c, kPrimary, kTexel, out);
    // Stage 0: RGB 2 x (0.5 x 0.1, 0.25 x 0.2, 1 x 0.3) = (0.1, 0.1, 0.6), alpha 0 x 0.4 = 0.
    // Stage 1: RGB 0.4 x (0.9, 0.7, 0.5). Stage 2: their sum.
    CHECK(rgba_is(out, 0.1f + 0.36f, 0.1f + 0.28f, 0.6f + 0.2f, 0));
  }

  // vsh_config() records where the colour is (semantics 0x08-0x0B): output 1's z and w, output
  // 2's x, output 3's y; and which semantics the outputs carry.
  {
    pica::Gpu g;
    const uint32_t map[4] = {0x03020100, 0x09081F1F, 0x1F1F1F0A, 0x1F1F0B1F};
    vt::config(g, 0, 0, 4, map);
    pica::VshConfig v;
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    CHECK(v.colour[0] == 6 && v.colour[1] == 7 && v.colour[2] == 8 && v.colour[3] == 13);
    CHECK(v.semantics == 0xF0F);
  }

  // The GLSL: a stage that reads the primary colour needs all four colour components mapped
  // (else SH_OUTMAP_O0); the colour comes from the outputs that carry it, clamped; a texture
  // source calls pica_texture<N>(), which the caller's text defines.
  {
    pica::Gpu g;
    stage(g, 0, 0x0E300E30, 0, 0x00010001, 0, 0);
    pass_on(g, 1);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    pica::VshConfig v = {};
    v.semantics = 0x70F;  // position and colour R, G, B: no alpha
    v.colour[0] = 6, v.colour[1] = 7, v.colour[2] = 8, v.colour[3] = 13;
    char* src = nullptr;
    CHECK(pica::combiner_glsl(c, v, "", &src) == 0x050 && src == nullptr);
    v.semantics = 0xF0F;
    v.outputs = 4;  // o0-o3
    CHECK(pica::combiner_glsl(c, v, "vec4 pica_texture0() { return vec4(1.0); }\n", &src) ==
          pica::kNumRegs);
    CHECK(src != nullptr);
    // every output declared, read or not (a separate program's interface).
    CHECK(strstr(src, "in vec4 pica_o0;\nin vec4 pica_o1;\nin vec4 pica_o2;\n"
                      "in vec4 pica_o3;\n") != nullptr);
    CHECK(strstr(src, "pica_primary = clamp(vec4(pica_o1.z, pica_o1.w, pica_o2.x, pica_o3.y), "
                      "0.0, 1.0);") != nullptr);
    CHECK(strstr(src, "vec4 pica_tex0 = pica_texture0();") != nullptr);
    CHECK(strstr(src, "pica_texture1") == nullptr && strstr(src, "in vec4 pica_o4;") == nullptr);
    free(src);
    // Without the primary colour, no output is read, but each is declared.
    stage(g, 0, 0x0EEE0EEE, 0, 0, 0, 0);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    v.semantics = 0x00F;
    CHECK(pica::combiner_glsl(c, v, nullptr, &src) == pica::kNumRegs);
    CHECK(strstr(src, "in vec4 pica_o3;\n") != nullptr && strstr(src, "pica_primary") == nullptr &&
          strstr(src, "pica_const[0]") != nullptr);
    // no buffer where no stage reads it, so that the GLSL stays as before.
    CHECK(strstr(src, "buf") == nullptr);
    free(src);
    // A stage reading it: the uniform, B(0), and TexEnv 2's inputs before stage 2.
    stage(g, 2, 0x0EED0EED, 0, 0, 0, 0);
    set(g, 0x0E0, 0x2200);
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    CHECK(pica::combiner_glsl(c, v, nullptr, &src) == pica::kNumRegs);
    CHECK(strstr(src, "uniform vec4 pica_buffer;\n") != nullptr &&
          strstr(src, "  vec4 buf = pica_buffer;\n") != nullptr &&
          strstr(src, "    buf.rgb = prev.rgb;\n    buf.a = prev.a;\n    vec3 x0 = buf.rgb;") !=
              nullptr);
    free(src);
  }

  // The fragment operations: a draw's values pass; each one stops.
  {
    const uint32_t ok[][2] = {{0x100, 0x00E40100}, {0x101, 0x01010000}, {0x104, 0x60},
                              {0x0E0, 0x1100}};
    struct Case {
      uint32_t reg, value;
    } cases[] = {{0x0E0, 0x1101}, {0x0E0, 0x7},       {0x100, 0x00E40000}, {0x100, 0x00E40101},
                 {0x100, 0x00E40103}, {0x101, 0x01010007}, {0x101, 0x01010600},
                 {0x101, 0x01010005}, {0x101, 0x01010008}, {0x101, 0x01010800},
                 {0x101, 0x01010003}, {0x101, 0x01010400}, {0x101, 0x11610003},
                 {0x101, 0x16110400}, {0x101, 0x01010080}, {0x101, 0x01014000},
                 // 5-7 with One, One (the factors Minimum and Maximum pass with) and each unlisted
                 // bit 4-6 and 12-13 stop at BLEND_FUNC too, not at COLORBUFFER_READ or nowhere
                 {0x101, 0x11110005}, {0x101, 0x11110006}, {0x101, 0x11110700},
                 {0x101, 0x01010010}, {0x101, 0x01010020}, {0x101, 0x01010040},
                 {0x101, 0x01011000}, {0x101, 0x01012000},
                 {0x101, 0x010E0000}, {0x101, 0x01F10000}, {0x101, 0x0E010000},
                 {0x101, 0xF1010000}, {0x104, 0x10061}, {0x104, 0x69}, {0x104, 0x63},
                 {0x105, 0x1},    {0x047, 0x1},       {0x062, 0x1},        {0x118, 0x1},
                 {0x065, 0x3}};
    pica::Gpu g;
    for (const auto& r : ok) set(g, r[0], r[1]);
    CHECK(pica::fragment_ops(g) == pica::kNumRegs);
    for (const Case& k : cases) {
      pica::Gpu h;
      for (const auto& r : ok) set(h, r[0], r[1]);
      set(h, k.reg, k.value);
      if (pica::fragment_ops(h) != k.reg) printf("0x%03X = 0x%08X\n", k.reg, k.value);
      CHECK(pica::fragment_ops(h) == k.reg);
    }
  }

  // The blend and the alpha test: six factor pairs and every documented
  // function decode, BLEND_COLOR is the constant, a blend that reads the colour buffer stops
  // when COLORBUFFER_READ does not allow it, one that does not read it passes.
  {
    pica::Gpu g;
    set(g, 0x112, 0xF);
    set(g, 0x101, 0x76C20000);  // RGB SrcColor, ConstantAlpha; alpha SrcAlpha, 1 - SrcAlpha
    set(g, 0x103, 0x40806010);
    set(g, 0x104, 0x6661);      // greater than 0x66
    pica::Fragment f;
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs);
    CHECK(f.blend && f.src[0] == 2 && f.dst[0] == 12 && f.src[1] == 6 && f.dst[1] == 7);
    CHECK(f.colour[0] == 0x10 / 255.0f && f.colour[1] == 0x60 / 255.0f &&
          f.colour[2] == 0x80 / 255.0f && f.colour[3] == 0x40 / 255.0f);
    CHECK(f.alpha_func == 6 && f.alpha_ref == 0x66);
    for (uint32_t fn = 0; fn < 14; ++fn) {
      set(g, 0x101, fn << 16 | (13 - fn) << 20 | fn << 24 | (13 - fn) << 28);
      CHECK(pica::fragment_config(g, &f) == pica::kNumRegs);
      CHECK(f.src[0] == fn && f.dst[0] == 13 - fn && f.src[1] == fn && f.dst[1] == 13 - fn);
    }
    // The test off: Always, whatever the function bits say; its reference is still read.
    set(g, 0x104, 0x7F70);
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && f.alpha_func == 1 &&
          f.alpha_ref == 0x7F);
    set(g, 0x104, 0x0001);  // on, Never
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && f.alpha_func == 0);
    // One, Zero on both halves is no blend; the colour buffer is then not read.
    set(g, 0x112, 0);
    set(g, 0x101, 0x01010000);
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && !f.blend);
    const uint32_t reads[] = {0x76760000, 0x01410000, 0x01810000, 0x81010000, 0x01160000,
                              0x10010000, 0x04010000, 0x09010000};
    for (const uint32_t r : reads) {
      set(g, 0x101, r);
      CHECK(pica::fragment_config(g, &f) == 0x112);
    }
    // A blend without the destination: Zero for the destination, no destination function.
    const uint32_t no_read[] = {0x01020000, 0x0D0A0000, 0x060C0000, 0x01060000};
    for (const uint32_t r : no_read) {
      set(g, 0x101, r);
      CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && f.blend);
    }
  }

  // The blend equations (3dbrew GPU/Internal Registers, BLEND_FUNC bits 0-2 RGB, 8-10
  // alpha): 0-2 with any factors, each half its own; Minimum (3) and Maximum (4) only with One,
  // One on their half; any equation but Add is a blend, even with One, Zero.
  {
    pica::Gpu g;
    set(g, 0x112, 0xF);
    set(g, 0x104, 0);
    pica::Fragment f;
    const struct {
      uint32_t value;
      uint8_t eq[2];
    } eqs[] = {{0x16160202, {2, 2}}, {0x11710201, {1, 2}}, {0x11110403, {3, 4}},
               {0x11110304, {4, 3}}, {0x01110003, {3, 0}}, {0x11010400, {0, 4}},
               {0x01010001, {1, 0}}, {0x01010100, {0, 1}}, {0x01010200, {0, 2}}};
    for (const auto& e : eqs) {
      set(g, 0x101, e.value);
      const bool ok = pica::fragment_config(g, &f) == pica::kNumRegs && f.blend &&
                      f.eq[0] == e.eq[0] && f.eq[1] == e.eq[1];
      if (!ok) printf("0x101 = 0x%08X\n", e.value);
      CHECK(ok);
    }
    set(g, 0x101, 0x16160202);
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && f.src[0] == 6 && f.dst[0] == 1 &&
          f.src[1] == 6 && f.dst[1] == 1);
    set(g, 0x101, 0x01010000);
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && !f.blend && f.eq[0] == 0 &&
          f.eq[1] == 0);
    // Minimum and Maximum read the colour buffer whatever else: with reading off they stop at
    // COLORBUFFER_READ, as a destination factor but Zero does.
    set(g, 0x112, 0);
    const uint32_t reads[] = {0x11110403, 0x01110003, 0x11010400, 0x16160202};
    for (const uint32_t r : reads) {
      set(g, 0x101, r);
      CHECK(pica::fragment_config(g, &f) == 0x112);
    }
    set(g, 0x101, 0x01010001);  // Subtract, One, Zero: no destination read
    CHECK(pica::fragment_config(g, &f) == pica::kNumRegs && f.blend && f.eq[0] == 1);
  }

  // The alpha test's GLSL: Always writes nothing, Never discards, the others compare.
  {
    pica::Gpu g;
    stage(g, 0, 0x0EEE0EEE, 0, 0, 0, 0);
    pass_on(g, 1);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
    pica::VshConfig v = {};
    v.semantics = 0x00F;
    const char* const want[8] = {"  discard;\n", nullptr, " == pica_alpha_ref)) discard;",
                                 " != pica_alpha_ref)) discard;", " < pica_alpha_ref)) discard;",
                                 " <= pica_alpha_ref)) discard;", " > pica_alpha_ref)) discard;",
                                 " >= pica_alpha_ref)) discard;"};
    for (uint8_t fn = 0; fn < 8; ++fn) {
      char* src = nullptr;
      CHECK(pica::combiner_glsl(c, v, nullptr, &src, fn) == pica::kNumRegs);
      CHECK(want[fn] == nullptr ? strstr(src, "discard") == nullptr &&
                                      strstr(src, "pica_alpha_ref") == nullptr
                                : strstr(src, want[fn]) != nullptr);
      free(src);
    }
  }
  return pass("combiner");
}
