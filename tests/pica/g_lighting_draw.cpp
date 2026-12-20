// Fragment lighting through the renderer (runtime/pica/lighting.h, replay/pipeline.cpp): a draw
// with lighting on whose stage 0 reads source 1 (the fragment primary colour)
// is drawn with source 1 the global plus the enabled lights' ambient colours plus each
// directional light's diffuse colour times max(L . N, 0), N from the vertex outputs'
// quaternion, clamped, alpha 1; the pixels are pinned by hand and equal combiner_run()'s colour
// over lighting_fragment()'s. What is not implemented stops by name with its reason in the STOP
// line, and writes nothing. The setup is a quad over a 16x16 RGBA8 target, texcoords 0..1 from
// the colour attribute, an 8x8 RGBA8 texture we wrote, nearest, with lighting on: lights 0 and 1,
// ambient only, towards (0, 0, 1); the quaternion o3, the same at every vertex (c0), so that
// every fragment has the same normal.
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

constexpr uint32_t kRamp = 0x18040000, kBlack = 0x18041000;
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

// The registers set, the draw not yet kicked off. `lit`: lighting on, lights 0 and 1
// (NUM_LIGHTS 1, PERMUTATION 0x10), directional, diffuse 0, CONFIG0 0x80000400, CONFIG1
// 0xFF7FFFFF; stage 0 RGB Modulate(source 1, texture 0), alpha Replace of texture 0. Else
// lighting off and stage 0 Replace of texture 0. Stages 1-5 pass it on.
void setup(pica::Gpu& g, pipeline::Pipeline& p, bool lit) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  put(g, 0x085, kRamp >> 3);
  put(g, 0x0C0, lit ? 0x0EE30E31u : 0x00030003u);
  put(g, 0x0C2, lit ? 1u : 0u);
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  put(g, 0x08F, lit ? 1u : 0u);
  put(g, 0x1C6, lit ? 0u : 1u);
  put(g, 0x1C0, 0);
  put(g, 0x1C2, 1);
  put(g, 0x1D9, 0x10);
  put(g, 0x1C3, 0x80000400);
  put(g, 0x1C4, 0xFF7FFFFF);
  for (uint32_t id = 0; id < 2; ++id) {
    put(g, pica::light_reg(id), 0x0FF3FCFF);
    put(g, pica::light_reg(id) + 3, 0x05A2208D);
    put(g, pica::light_reg(id) + 9, 1);
    put(g, pica::light_reg(id) + 5, 0x3C00);  // float1.5.10 Z 1.0
  }
  put(g, 0x1D4, 1);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                           f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), c(0), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 5, &d, 1);
  uniform(g, 0, 0, 0, 1, 0);  // the quaternion of the normal (0, 0, 1)
  const uint32_t map[4] = {kMap[0], kMap[1], kMap[2], 0x07060504};
  config(g, 0, 0, 4, map);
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
  fill(kRamp, 0x40, 0x50, 0x60, 0x70);
  fill(kBlack, 0, 0, 0, 0x80);
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  // The buffer filled with the plain texture first: what a draw that is not done leaves.
  auto plain = [&p]() {
    pica::Gpu g;
    setup(g, p, false);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && all(0x40, 0x50, 0x60, 0x70));
  };
  // A stop: the register's line, the case with its reason, nothing written.
  auto stopped = [&p](pica::Gpu& g, const char* line, const char* stop_case) {
    const bool ok = line_is(g.status(), line) && p.stop_case() != nullptr &&
                    strcmp(p.stop_case(), stop_case) == 0;
    if (!ok) printf("not stopped as %s: %s\n", stop_case, p.stop_case() ? p.stop_case() : "-");
    return ok && all(0x40, 0x50, 0x60, 0x70);
  };

  // A positional light with a diffuse colour: the light's register, by name and reason.
  plain();
  {
    pica::Gpu g;
    setup(g, p, true);
    put(g, pica::light_reg(1) + 2, 0x00100000);
    put(g, pica::light_reg(1) + 9, 0);
    go(g);
    CHECK(stopped(g, "pica: STOP LIGHT1_CONFIG (0x159) frame 0",
                  "LIGHT1_CONFIG (0x159) is a positional light with a diffuse colour: not "
                  "implemented"));
  }
  // A lookup table other than D0 enabled (D1), while source 2 is read and an enabled light's
  // specular1 is not 0 (what D1 would scale).
  plain();
  {
    pica::Gpu g;
    setup(g, p, true);
    put(g, 0x0C0, 0x0EE30E32);
    put(g, pica::light_reg(0) + 1, 0x01004010);
    put(g, 0x1C4, 0xFF7DFFFF);
    go(g);
    CHECK(stopped(g, "pica: STOP LIGHTING_CONFIG1 (0x1C4) frame 0",
                  "LIGHTING_CONFIG1 (0x1C4) enables a lookup table: not implemented"));
  }
  // A diffuse colour while the vertex outputs carry no quaternion (three outputs): the output
  // map, also when the same stages' program without lights is already in the cache.
  {
    targets::Targets tg2(vram);
    pipeline::Pipeline p2(tg2, vram, fcram);
    pica::Gpu u;
    setup(u, p2, true);
    config(u, 0, 0, 3, kMap);
    go(u);
    CHECK(u.status().stop == pica::Stop::kNone && all(45, 0x50, 0x60, 0x70));
    pica::Gpu g;
    setup(g, p2, true);
    config(g, 0, 0, 3, kMap);
    put(g, pica::light_reg(0) + 2, 0x00100000);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP SH_OUTMAP_O0 (0x050) frame 0") &&
          all(45, 0x50, 0x60, 0x70));
    // p2 put its linked program in use: p, which drew before, is told by forget_gl_state().
    p.forget_gl_state();
  }
  // Source 2 (the secondary colour) in stage 0, Modulate(source 2, texture 0): with every table
  // off it is the lights' specular0 colours summed (g_lighting_specular has the rest), here
  // light 0's R 0x80, G 0x40, B 0x20 and light 1's 0, and it needs no view vector (this setup
  // has none): x 0x40, 0x50, 0x60 / 0xFF = 32.1, 20.1, 12.05.
  plain();
  {
    pica::Gpu g;
    setup(g, p, true);
    put(g, 0x0C0, 0x0EE30E32);
    put(g, pica::light_reg(0), 0x08010020);
    put(g, pica::light_reg(1), 0);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr &&
                    all(32, 20, 12, 0x70);
    if (!ok) printf("case: source 2, every table off\n");
    CHECK(ok);
  }
  // Drawn. Each case: registers over the setup, the pixel every fragment writes (by hand: the
  // 8-bit colour sums, clamped at 0xFF, times the texel 0x40, 0x50, 0x60 of alpha 0x70, the GL
  // write rounding to nearest), checked also against combiner_run() on the decoded combiner.
  const float s = sqrtf(0.5f), k = sqrtf(0.9f);
  const struct {
    const char* what;
    uint32_t regs[7][2];  // {0, 0}: none
    uint8_t want[4];
    float q[4];           // the quaternion, c0; all 0: (0, 0, 1, 0)
  } drawn[] = {
      // Two lights 0, 1 (the setup), ambient 0x5A, 0x88, 0x8D each, the global 0: R 0xB4; G
      // 0x110 and B 0x11A saturate. 0xB4 x 0x40 / 0xFF = 45.2; G, B the texel's.
      {"two lights, G and B saturating", {}, {45, 0x50, 0x60, 0x70}, {}},
      // One light (NUM_LIGHTS 0), the global 0x10 each: 0x6A, 0x98, 0x9D; x 0x40, 0x50, 0x60 /
      // 0xFF = 26.6, 47.7, 59.1.
      {"one light over the global", {{0x1C2, 0}, {0x1C0, 0x01004010}}, {27, 48, 59, 0x70},
       {}},
      // Three lights in the order 7, 2, 4 (PERMUTATION 0x427), their ambients R 0x20 B 0x10;
      // R 0x10 G 0x30; 0x08 each; light 0 (0x5A, 0x88, 0x8D) not enabled: 0x38, 0x38, 0x18;
      // 14.05, 17.6, 9.04.
      {"three lights by the permutation",
       {{0x1C2, 2}, {0x1D9, 0x427}, {0x1B3, 0x02000010}, {0x163, 0x0100C000},
        {0x183, 0x00802008}},
       {14, 18, 9, 0x70}, {}},
      // The global ambient alone counts (0x80, 0x40, 0x20; both lights' ambients 0): 32.1,
      // 20.1, 12.05.
      {"the global ambient, lights at 0", {{0x1C0, 0x08010020}, {0x143, 0}, {0x153, 0}},
       {32, 20, 12, 0x70}, {}},
      // The alpha from source 1 too (stage 0 alpha Modulate(source 1, texture 0)): 1.0 x 0x70.
      {"alpha Modulate(source 1, texture 0)", {{0x0C0, 0x0E310E31}, {0x0C2, 0x00010001}},
       {45, 0x50, 0x60, 0x70}, {}},
      // The diffuse terms, both ambients 0 and the global 0 unless named. Light 0's diffuse
      // 0x80, 0x40, 0x20 head-on (L = N = (0, 0, 1)): x 0x40, 0x50, 0x60 / 0xFF = 32.1, 20.1,
      // 12.05.
      {"diffuse head-on", {{0x143, 0}, {0x153, 0}, {0x142, 0x08010020}}, {32, 20, 12, 0x70},
       {}},
      // White from (1, 1, 1) (0x389E each): 1 / sqrt(3) = 0.57735 of 0x40, 0x50, 0x60: 36.95,
      // 46.19, 55.43.
      {"diffuse from (1, 1, 1)",
       {{0x143, 0}, {0x153, 0}, {0x142, 0x0FF3FCFF}, {0x144, 0x389E389E}, {0x145, 0x389E}},
       {37, 46, 55, 0x70}, {}},
      // White from behind ((0, 0, -1)): 0, not negative; the global 0x10 each: 4.02, 5.02, 6.02.
      {"diffuse facing away",
       {{0x143, 0}, {0x153, 0}, {0x1C0, 0x01004010}, {0x142, 0x0FF3FCFF}, {0x145, 0xBC00}},
       {4, 5, 6, 0x70}, {}},
      // Light 0 0xC0, 0x40, 0 and light 1 0x80, 0x40, 0x20, both head-on: R 0x140 clamps to
      // 0xFF (0x40), G 0x80 (40.2), B 0x20 (12.05).
      {"two diffuse lights, R clamped",
       {{0x143, 0}, {0x153, 0}, {0x142, 0x0C010000}, {0x152, 0x08010020}},
       {0x40, 40, 12, 0x70}, {}},
      // The global 0x10 each under light 0's 0x80, 0x40, 0x20: 0x90, 0x50, 0x30: 36.1, 25.1,
      // 18.07.
      {"diffuse over the global ambient",
       {{0x143, 0}, {0x153, 0}, {0x1C0, 0x01004010}, {0x142, 0x08010020}},
       {36, 25, 18, 0x70}, {}},
      // q = (0, s, 0, s), 90 degrees about y: N = (1, 0, 0) by q v q* (the w terms' sign); white
      // from (1, 0, 0) (X 0x3C00, Z 0): the texel itself. q* v q would give (-1, 0, 0): black.
      {"the quaternion's w",
       {{0x143, 0}, {0x153, 0}, {0x142, 0x0FF3FCFF}, {0x144, 0x3C00}, {0x145, 0}},
       {0x40, 0x50, 0x60, 0x70},
       {0, s, 0, s}},
      // The quaternion for n = (0.6, 0, 0.8): (0.3 / k, 0, k, 0), k = sqrt(0.9); white from
      // (1, 0, 0): 0.6 of 0x40, 0x50, 0x60: 38.4, 48, 57.6.
      {"quaternion for n = (0.6, 0, 0.8)",
       {{0x143, 0}, {0x153, 0}, {0x142, 0x0FF3FCFF}, {0x144, 0x3C00}, {0x145, 0}},
       {38, 48, 58, 0x70},
       {0.3f / k, 0, k, 0}},
      // q = (s, 0, 0, s), 90 degrees about x: N = (0, -1, 0) by q v q*. White from (0, 0, 1)
      // adds nothing (N . L = 0; an N with z = x^2 + y^2 + ... would add the texel): the global
      // 0x10 each, 4.02, 5.02, 6.02. White from (0, -1, 0) (Y -1.0, Z 0): the texel itself (the
      // sign of the x w term in N's y; with + it would be black).
      {"about x: nothing from (0, 0, 1)",
       {{0x143, 0}, {0x153, 0}, {0x1C0, 0x01004010}, {0x142, 0x0FF3FCFF}},
       {4, 5, 6, 0x70},
       {s, 0, 0, s}},
      {"about x: the texel from (0, -1, 0)",
       {{0x143, 0}, {0x153, 0}, {0x142, 0x0FF3FCFF}, {0x144, 0xBC000000}, {0x145, 0}},
       {0x40, 0x50, 0x60, 0x70},
       {s, 0, 0, s}},
      // q = (0, s, 0, s): N = (1, 0, 0), so white from (0, 0, 1) adds nothing (the y^2 term of
      // N's z): the global 0x10 each.
      {"about y: nothing from (0, 0, 1)",
       {{0x143, 0}, {0x153, 0}, {0x1C0, 0x01004010}, {0x142, 0x0FF3FCFF}},
       {4, 5, 6, 0x70},
       {0, s, 0, s}},
      // Not unit (0, 0, 2, 0): normalized, the head-on case's pixel.
      {"a quaternion not unit", {{0x143, 0}, {0x153, 0}, {0x142, 0x08010020}},
       {32, 20, 12, 0x70},
       {0, 0, 2, 0}},
      // D0 enabled: specular only, the head-on case's pixel.
      {"D0 enabled", {{0x143, 0}, {0x153, 0}, {0x142, 0x08010020}, {0x1C4, 0xFF7EFFFF}},
       {32, 20, 12, 0x70}, {}},
  };
  for (const auto& k : drawn) {
    plain();
    pica::Gpu g;
    setup(g, p, true);
    for (const auto& r : k.regs)
      if (r[0] != 0) put(g, r[0], r[1]);
    float q[4] = {k.q[0], k.q[1], k.q[2], k.q[3]};
    if (q[0] == 0 && q[1] == 0 && q[2] == 0 && q[3] == 0) q[2] = 1;
    uniform(g, 0, q[0], q[1], q[2], q[3]);
    // The reference: combiner_run() on the decoded combiner, the texel and the vertex colour
    // (texcoords, unread by stage 0), rounded as GL writes it.
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    const float texel[3][4] = {{0x40 / 255.0f, 0x50 / 255.0f, 0x60 / 255.0f, 0x70 / 255.0f}};
    const float primary[4] = {0, 0, 0, 1};
    float lit[4], ref[4];
    pica::lighting_fragment(c.lit_primary, c.lit_light, q, lit);
    pica::combiner_run(c, primary, texel, ref, lit);
    bool same = true;
    for (uint32_t n = 0; n < 4; ++n) same &= uint8_t(ref[n] * 255.0f + 0.5f) == k.want[n];
    if (!same) printf("%s: combiner_run %f %f %f %f\n", k.what, ref[0], ref[1], ref[2], ref[3]);
    CHECK(same);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr &&
                    all(k.want[0], k.want[1], k.want[2], k.want[3]);
    if (!ok) printf("case: %s\n", k.what);
    CHECK(ok);
  }
  // All eight lights (NUM_LIGHTS 7, PERMUTATION 0x76543210), each directional towards (0, 0, 1),
  // ambient 0: lights 0-6 diffuse R 0x10 each, light 7 diffuse B 0x40. Every one counts: R
  // 0x70, G 0, B 0x40, x 0x40, 0x50, 0x60 / 0xFF = 28.1, 0, 24.1.
  {
    plain();
    pica::Gpu g;
    setup(g, p, true);
    put(g, 0x1C2, 7);
    put(g, 0x1D9, 0x76543210);
    for (uint32_t id = 0; id < 8; ++id) {
      put(g, pica::light_reg(id) + 2, id < 7 ? 0x01000000u : 0x40u);
      put(g, pica::light_reg(id) + 3, 0);
      put(g, pica::light_reg(id) + 9, 1);
      put(g, pica::light_reg(id) + 5, 0x3C00);
    }
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && all(28, 0, 24, 0x70);
    if (!ok) printf("case: eight diffuse lights\n");
    CHECK(ok);
  }
  // The same stages, vertex program and outputs twice in one pipeline, the quaternion's
  // components in o3 mapped otherwise the second time (x, y, z, w to semantics 7, 4, 5, 6, so
  // that c0's (0, 0, 1, 0) is q = (0, 1, 0, 0) and N = (0, 0, -1)): the second program reads
  // the quaternion where its map puts it, not where the first's did (fshader::Cache's key).
  // White from (0, 0, 1) over the global 0x10: the texel, then the global alone (4, 5, 6).
  {
    targets::Targets tg3(vram);
    pipeline::Pipeline p3(tg3, vram, fcram);
    const uint32_t other[4] = {kMap[0], kMap[1], kMap[2], 0x06050407};
    for (uint32_t n = 0; n < 2; ++n) {
      pica::Gpu g;
      setup(g, p3, true);
      if (n == 1) config(g, 0, 0, 4, other);
      put(g, 0x143, 0);
      put(g, 0x153, 0);
      put(g, 0x1C0, 0x01004010);
      put(g, 0x142, 0x0FF3FCFF);
      go(g);
      const bool ok = g.status().stop == pica::Stop::kNone &&
                      (n == 0 ? all(0x40, 0x50, 0x60, 0x70) : all(4, 5, 6, 0x70));
      if (!ok) printf("case: the quaternion mapped otherwise, draw %u\n", n);
      CHECK(ok);
    }
  }
  // The same stages with lighting off first (the texture's RGB is 0, so the draw is black while
  // source 1 reads (0, 0, 0, 0) with lighting off), then lit: the two programs differ (the lit
  // one reads pica_lit), so the second must not reuse the first's (fshader::Cache's key). A
  // pipeline of its own, so that the lighting-off draw's program is made first.
  {
    targets::Targets tg2(vram);
    pipeline::Pipeline p2(tg2, vram, fcram);
    pica::Gpu u;
    setup(u, p2, true);
    put(u, 0x085, kBlack >> 3);
    put(u, 0x08F, 0);
    put(u, 0x1C6, 1);
    go(u);
    CHECK(u.status().stop == pica::Stop::kNone && p2.stop_case() == nullptr &&
          all(0, 0, 0, 0x80));
    pica::Gpu g;
    setup(g, p2, true);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && all(45, 0x50, 0x60, 0x70);
    if (!ok) printf("case: lit after the same stages with lighting off\n");
    CHECK(ok);
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("lighting_draw");
}
