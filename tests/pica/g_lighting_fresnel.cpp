// The fragment lighting's Fresnel alphas through the renderer (runtime/pica/lighting.h,
// replay/pipeline.cpp): a draw with lighting on, Fresnel selector 1, 2 or 3, one light and the FR
// table writes source 1's alpha, source 2's or both as scale x FR(input), clamped to 0..1, using table 3 and the D0 abs
// rule; where the environment configuration has no FR table it reads 1.0. The pixels are pinned
// by hand and equal combiner_run()'s colour over lighting_colours()'s; what is not implemented
// stops by name. The setup is g_lighting_specular's (a quad over a 16x16 RGBA8 target, an 8x8
// RGBA8 texture of alpha 0x70), with the quaternion in o3 (c0) and the view vector in o4 (c1),
// the same at every vertex; light 0 alone, directional towards (0, 0, 1), its colours 0, and an
// FR table (table 3) of the identity under unsigned indexing (entry i: value 16 i / 4096 = i /
// 256, delta 8 / 2048 = 1 / 256, so the lookup of x is x); stage 0 RGB Replace of texture 0,
// alpha Replace of source 1.
#include <math.h>

#include <GLES3/gl32.h>

#include "egl.h"
#include "lighting.h"
#include "pipeline.h"
#include "targets.h"
#include "texture.h"
#include "vsh_test.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

constexpr uint32_t kTexture = 0x18040000;
void fill(uint32_t pa, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  for (uint32_t y = 0; y < 8; ++y)
    for (uint32_t x = 0; x < 8; ++x) {
      uint8_t* p = mem(pa) + 4 * pica::tiled_index(x, y, 8);
      p[0] = a, p[1] = b, p[2] = g, p[3] = r;
    }
}

const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, 0x18020000 >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
    {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
    {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
    {0x041, 0x420000}, {0x043, 0x420000}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x0F00},
    {0x100, 0x00E40100}, {0x101, 0x01010000},
    {0x080, 0x00011001}, {0x064, 1}, {0x082, 8u << 16 | 8}, {0x083, 0},
    {0x084, 0}, {0x08E, pica::kTexRGBA8}};

constexpr uint32_t kConfig0Fr = 0x80000414;  // selector 1, environment configuration 1
constexpr uint32_t kConfig1Fr = 0xFF77FFFF;  // FR on, everything else off

// The registers set, the draw not yet kicked off: lighting on, light 0 alone (NUM_LIGHTS 0),
// directional, one-sided, towards (0, 0, 1), all its colours 0; CONFIG0 configuration 1 and
// Fresnel selector 1 (FR available), FR on, input N . V (LUTINPUT_SELECT bits 12-14 = 2), abs on
// (LUTINPUT_ABS bit 13 clear), scale 1x; table 3 the identity; stage 0 RGB Replace of texture 0,
// alpha Replace of source 1; stages 1-5 pass it on. Five outputs: the position, the colour
// (texcoords), o2, the quaternion o3 = c0 and the view vector o4 = c1.
void setup(pica::Gpu& g, pipeline::Pipeline& p) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  put(g, 0x085, kTexture >> 3);
  put(g, 0x0C0, 0x0EE10E33);  // RGB arg0 source 3 (texture 0), alpha arg0 source 1
  put(g, 0x0C2, 0);           // Replace both halves
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  put(g, 0x08F, 1);
  put(g, 0x1C6, 0);
  put(g, 0x1C0, 0);
  put(g, 0x1C2, 0);
  put(g, 0x1D9, 0x10);
  put(g, 0x1C3, kConfig0Fr);
  put(g, 0x1C4, kConfig1Fr);
  put(g, 0x1D0, 0);
  put(g, 0x1D1, 2u << 12);
  put(g, 0x1D2, 0);
  for (uint32_t id = 0; id < 2; ++id) {
    put(g, pica::light_reg(id), 0);
    put(g, pica::light_reg(id) + 1, 0);
    put(g, pica::light_reg(id) + 2, 0);
    put(g, pica::light_reg(id) + 3, 0);
    put(g, pica::light_reg(id) + 9, 1);
    put(g, pica::light_reg(id) + 4, 0);
    put(g, pica::light_reg(id) + 5, 0x3C00);  // float1.5.10 Z 1.0
  }
  put(g, 0x1D4, 1);
  put(g, 0x1C5, 3u << 8);  // table 3 (FR), entry 0
  for (uint32_t i = 0; i < 256; ++i) put(g, 0x1C8 + i % 8, 16 * i | 8u << 12);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                           f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), c(0), 0, 0),
                           f1(kMov, o(4), c(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 6, &d, 1);
  const uint32_t map[5] = {kMap[0], kMap[1], kMap[2], 0x07060504, 0x1F141312};
  config(g, 0, 0, 5, map);
}

void go(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

// Every pixel of the bound 16x16 colour buffer exactly R, G, B, A.
bool all(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  uint8_t px[16 * 16 * 4];
  glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
  for (uint32_t i = 0; i < 16 * 16; ++i)
    if (px[4 * i] != r || px[4 * i + 1] != g || px[4 * i + 2] != b || px[4 * i + 3] != a) {
      printf("pixel %u: %02X %02X %02X %02X\n", i, px[4 * i], px[4 * i + 1], px[4 * i + 2],
             px[4 * i + 3]);
      return false;
    }
  return true;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  const uint16_t quad_index[6] = {0, 1, 2, 0, 2, 3};
  memcpy(mem(0x18010100), quad_index, sizeof quad_index);
  const float quad[4][8] = {{-1, -1, -0.5f, 1, 0, 0, 0, 1}, {1, -1, -0.5f, 1, 1, 0, 0, 1},
                            {1, 1, -0.5f, 1, 1, 1, 0, 1}, {-1, 1, -0.5f, 1, 0, 1, 0, 1}};
  memcpy(mem(0x18010200), quad, sizeof quad);
  fill(kTexture, 0x40, 0x50, 0x60, 0x70);
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  // What a draw that is not done leaves: the buffer cleared to the plain texture first.
  auto plain = [&p]() {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x08F, 0);
    put(g, 0x1C6, 1);
    put(g, 0x0C0, 0x00030003);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && all(0x40, 0x50, 0x60, 0x70));
  };

  const float k = sqrtf(0.9f);
  const float q6[4] = {0.3f / k, 0, k, 0}, qz[4] = {0, 0, 1, 0};
  const float vz[3] = {0, 0, 1}, v34[3] = {0, 3, 4}, vback[3] = {0, -6, -8};
  const float vpos[3] = {0, -3, -4};
  const struct {
    const char* what;
    uint32_t regs[8][2];  // {0, 0}: none
    const float *q, *view;
    uint8_t want_a;
  } drawn[] = {
      // N . V with the view vector (0, 0, 1) and N = (0.6, 0, 0.8): 0.8, 204.
      {"FR N . V, view (0, 0, 1)", {}, q6, vz, 204},
      // View (0, 3, 4): V^ = (0, 0.6, 0.8), N . V = 0.64, 163.2.
      {"FR N . V, view (0, 3, 4)", {}, q6, v34, 163},
      // Abs off (LUTINPUT_ABS bit 13 set): signed lookup of 0.64 gives 0.32, 81.6.
      {"FR signed, abs off", {{0x1D0, 1u << 13}}, q6, v34, 82},
      // N = (0, 0, 1), V^ = (0, -0.6, -0.8): x = -0.8; abs on clamps to 0, signed gives 0.6.
      {"FR abs on, x negative", {}, qz, vback, 0},
      {"FR signed, x negative", {{0x1D0, 1u << 13}}, qz, vback, 153},
      // Scale 0.5x (code 7) of 0.64: 0.32, 81.6; 2x (code 1): 1.28 clamps to 1.0.
      {"FR scale 0.5x", {{0x1D2, 7u << 12}}, q6, v34, 82},
      {"FR scale 2x", {{0x1D2, 1u << 12}}, q6, v34, 255},
      // Environment configuration 3 (D0, D1, FR): N . H selector 0, H = V^ + L = (0, 0.6, 1.8),
      // N . H = 1.44 / sqrt(3.6) = 0.75895, 193.53.
      {"FR N . H, configuration 3",
       {{0x1C3, 0x80000434}, {0x1D1, 0}}, q6, v34, 194},
      // V . H selector 1: (0.36 + 1.44) / sqrt(3.6) = 0.94868, 241.91.
      {"FR V . H", {{0x1D1, 1u << 12}}, q6, v34, 242},
      // L . N selector 3: 0.8, 204.
      {"FR L . N", {{0x1D1, 3u << 12}}, q6, v34, 204},
      // No FR table in configurations 0, 2 and 4: reads 1.0, with scale 0.5x not applied and
      // x negative.
      {"FR unavailable, configuration 0",
       {{0x1C3, 0x80000404}, {0x1D2, 7u << 12}}, qz, vback, 255},
      {"FR unavailable, configuration 2",
       {{0x1C3, 0x80000424}, {0x1D2, 7u << 12}}, qz, vback, 255},
      {"FR unavailable, configuration 4",
       {{0x1C3, 0x80000444}, {0x1D2, 7u << 12}}, qz, vback, 255},
      // Positional light (LIGHT0_CONFIG bit 0 clear), position P = (0, 3, 5), view (0, -3, -4):
      // X = -view = (0, 3, 4), L = P - X = (0, 0, 1); N . H = 0.2 / sqrt(0.4) = 0.31623, 80.64.
      {"FR positional, N . H",
       {{0x1D1, 0}, {0x149, 0}, {0x144, 0x42000000}, {0x145, 0x4500}}, qz, vpos, 81},
  };
  // One case: the registers of `regs` over setup()'s, the quaternion and view vector; the
  // reference and the drawn pixels are `want`.
  auto draw = [&](const char* what, const uint32_t (&regs)[8][2], const float* q,
                  const float* view, const uint8_t (&want)[4]) {
    plain();
    pica::Gpu g;
    setup(g, p);
    for (const auto& r : regs)
      if (r[0] != 0) put(g, r[0], r[1]);
    uniform(g, 0, q[0], q[1], q[2], q[3]);
    uniform(g, 1, view[0], view[1], view[2], 1);
    // The reference: combiner_run() over lighting_colours() on the decoded combiner, rounded as
    // GL writes it.
    pica::Combiner c;
    const uint32_t got = pica::combiner_config(g, &c);
    if (got != pica::kNumRegs)
      printf("%s: 0x%03X %s\n", what, got, c.stop_why ? c.stop_why : "-");
    CHECK(got == pica::kNumRegs && c.lit);
    const float texel[3][4] = {{0x40 / 255.0f, 0x50 / 255.0f, 0x60 / 255.0f, 0x70 / 255.0f}};
    const float primary[4] = {0, 0, 0, 1};
    float lit[4], lit2[4], ref[4];
    pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                           c.lit_fr_lut, q, view, texel[0], lit, lit2);
    pica::combiner_run(c, primary, texel, ref, lit, lit2);
    bool same = true;
    for (uint32_t n = 0; n < 4; ++n) same &= uint8_t(ref[n] * 255.0f + 0.5f) == want[n];
    if (!same) printf("%s: combiner_run %f %f %f %f\n", what, ref[0], ref[1], ref[2], ref[3]);
    CHECK(same);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr &&
                    all(want[0], want[1], want[2], want[3]);
    if (!ok) printf("case: %s\n", what);
    CHECK(ok);
  };
  for (const auto& t : drawn) {
    const uint8_t want[4] = {0x40, 0x50, 0x60, t.want_a};
    draw(t.what, t.regs, t.q, t.view, want);
  }
  // Selectors 2 and 3, the FR value in the secondary alpha (and, with 3, the primary). Stage 0's
  // sources are source 1 and 2: kBoth, RGB the alpha of source 2 (operand 2) and alpha that of
  // source 1; kTwo, both halves source 2's alpha, so that source 1 is not read. N . V of q6 and
  // v34 is 0.64 (163), L . N 0.8 (204); an alpha the selector does not name is 255.
  constexpr uint32_t kBoth = 0x0EE10E32, kTwo = 0x0EE20E32, kAlphaOp = 2;
  constexpr uint32_t kSel2 = kConfig0Fr + (1u << 2), kSel3 = kConfig0Fr + (2u << 2);
  const struct {
    const char* what;
    uint32_t regs[8][2];
    const float *q, *view;
    uint8_t want[4];
  } second[] = {
      {"selector 2, source 2 alone", {{0x1C3, kSel2}, {0x0C0, kTwo}, {0x0C1, kAlphaOp}}, q6, v34,
       {163, 163, 163, 163}},
      {"selector 2, both read", {{0x1C3, kSel2}, {0x0C0, kBoth}, {0x0C1, kAlphaOp}}, q6, v34,
       {163, 163, 163, 255}},
      {"selector 2, source 1 alone", {{0x1C3, kSel2}}, q6, v34, {0x40, 0x50, 0x60, 255}},
      {"selector 3, both read", {{0x1C3, kSel3}, {0x0C0, kBoth}, {0x0C1, kAlphaOp}}, q6, v34,
       {163, 163, 163, 163}},
      {"selector 3, source 2 alone", {{0x1C3, kSel3}, {0x0C0, kTwo}, {0x0C1, kAlphaOp}}, q6, v34,
       {163, 163, 163, 163}},
      {"selector 3, source 1 alone", {{0x1C3, kSel3}}, q6, v34, {0x40, 0x50, 0x60, 163}},
      {"selector 1, both read", {{0x0C0, kBoth}, {0x0C1, kAlphaOp}}, q6, v34,
       {255, 255, 255, 163}},
      // The light's vector is read by the input alone, its colours 0.
      {"selector 2, L . N", {{0x1C3, kSel2}, {0x1D1, 3u << 12}, {0x0C0, kTwo}, {0x0C1, kAlphaOp}},
       q6, v34, {204, 204, 204, 204}},
      // Positional light, N . H 0.31623 as above (80.64).
      {"selector 2, positional",
       {{0x1C3, kSel2}, {0x1D1, 0}, {0x149, 0}, {0x144, 0x42000000}, {0x145, 0x4500},
        {0x0C0, kTwo}, {0x0C1, kAlphaOp}},
       qz, vpos, {81, 81, 81, 81}},
      {"selector 3, abs off",
       {{0x1C3, kSel3}, {0x1D0, 1u << 13}, {0x0C0, kBoth}, {0x0C1, kAlphaOp}}, q6, v34,
       {82, 82, 82, 82}},
      // Light 0's SPECULAR1 0x40 per channel: the secondary colour and its alpha together.
      {"selector 2, specular and alpha",
       {{0x1C3, kSel2}, {0x141, 0x04010040}, {0x0C0, kTwo}}, q6, v34, {64, 64, 64, 163}},
      {"selector 3, no FR table",
       {{0x1C3, 0x8000040C}, {0x0C0, kBoth}, {0x0C1, kAlphaOp}}, qz, vback,
       {255, 255, 255, 255}},
  };
  for (const auto& t : second) draw(t.what, t.regs, t.q, t.view, t.want);
  // What stops: two lights at NUM_LIGHTS, FR off with selector 1 at CONFIG1, input 4 at
  // LUTINPUT_SELECT; each writes nothing.
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x1C2, 1);
    go(g);
    const bool ok =
        line_is(g.status(), "pica: STOP LIGHTING_NUM_LIGHTS (0x1C2) frame 0") &&
        p.stop_case() != nullptr &&
        strcmp(p.stop_case(),
               "LIGHTING_NUM_LIGHTS (0x1C2) Fresnel with more than one light: not implemented") ==
            0 &&
        all(0x40, 0x50, 0x60, 0x70);
    if (!ok) printf("case: two lights: %s\n", p.stop_case() ? p.stop_case() : "-");
    CHECK(ok);
  }
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x1C4, 0xFF7FFFFF);  // FR off
    go(g);
    const bool ok =
        line_is(g.status(), "pica: STOP LIGHTING_CONFIG1 (0x1C4) frame 0") &&
        p.stop_case() != nullptr &&
        strcmp(p.stop_case(), "LIGHTING_CONFIG1 (0x1C4) selects fresnel with the FR table "
                              "disabled: not implemented") == 0 &&
        all(0x40, 0x50, 0x60, 0x70);
    if (!ok) printf("case: FR off: %s\n", p.stop_case() ? p.stop_case() : "-");
    CHECK(ok);
  }
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x1D1, 4u << 12);
    go(g);
    const bool ok =
        line_is(g.status(), "pica: STOP LIGHTING_LUTINPUT_SELECT (0x1D1) frame 0") &&
        p.stop_case() != nullptr &&
        strcmp(p.stop_case(), "LIGHTING_LUTINPUT_SELECT (0x1D1) selects an FR input of the spot "
                              "direction or the tangent: not implemented") == 0 &&
        all(0x40, 0x50, 0x60, 0x70);
    if (!ok) printf("case: FR input 4: %s\n", p.stop_case() ? p.stop_case() : "-");
    CHECK(ok);
  }
  // The view vector not among the outputs (four outputs): N . V stops at the output map; L . N
  // reads no view vector for a directional light and is drawn (204). Each in a pipeline of its
  // own, so that no program of the five-output draws is in the cache.
  {
    targets::Targets tg2(vram);
    pipeline::Pipeline p2(tg2, vram, fcram);
    const uint32_t map[4] = {kMap[0], kMap[1], kMap[2], 0x07060504};
    pica::Gpu u;
    setup(u, p2);
    config(u, 0, 0, 4, map);
    put(u, 0x1D1, 3u << 12);
    uniform(u, 0, q6[0], q6[1], q6[2], q6[3]);
    go(u);
    CHECK(u.status().stop == pica::Stop::kNone && all(0x40, 0x50, 0x60, 204));
    pica::Gpu g;
    setup(g, p2);
    config(g, 0, 0, 4, map);
    uniform(g, 0, q6[0], q6[1], q6[2], q6[3]);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP SH_OUTMAP_O0 (0x050) frame 0") &&
          all(0x40, 0x50, 0x60, 204));
    p.forget_gl_state();
  }
  // The quaternion not among the outputs (three outputs): Fresnel needs it even with its colours
  // zero; L . N with the quaternion mapped (four outputs, no view) is drawn first (204).
  {
    targets::Targets tg3(vram);
    pipeline::Pipeline p3(tg3, vram, fcram);
    const uint32_t map[4] = {kMap[0], kMap[1], kMap[2], 0x07060504};
    pica::Gpu u;
    setup(u, p3);
    config(u, 0, 0, 4, map);
    put(u, 0x1D1, 3u << 12);
    uniform(u, 0, q6[0], q6[1], q6[2], q6[3]);
    go(u);
    CHECK(u.status().stop == pica::Stop::kNone && all(0x40, 0x50, 0x60, 204));
    pica::Gpu g;
    setup(g, p3);
    config(g, 0, 0, 3, kMap);
    uniform(g, 0, qz[0], qz[1], qz[2], qz[3]);
    uniform(g, 1, vz[0], vz[1], vz[2], 1);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP SH_OUTMAP_O0 (0x050) frame 0") &&
          all(0x40, 0x50, 0x60, 204));
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("lighting_fresnel");
}
