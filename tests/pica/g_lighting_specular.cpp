// The fragment lighting's secondary colour through the renderer (runtime/pica/lighting.h,
// replay/pipeline.cpp): a draw with lighting on whose stage 0 reads source 2
// is drawn with source 2 the sum over the lights of specular0 x D0 (the table at its input,
// scaled) plus specular1, each with its geometric factor when on, under clamp highlights when on,
// clamped; the pixels are pinned by hand and equal combiner_run()'s colour over
// lighting_colours()'s. Every case runs in one pipeline, so a program whose text another case's
// lighting would change is not reused (fshader::Cache's key). What is not implemented stops by
// name. The setup is g_lighting_draw's (a quad over a 16x16 RGBA8 target, an 8x8 RGBA8 texture
// of alpha 0x70), with the quaternion in o3 (c0) and the view vector in o4 (c1), the same at
// every vertex; light 0 alone, directional towards (0, 0, 1), specular0 white, and a D0 table of
// the identity under unsigned indexing (entry i: value 16 i / 4096 = i / 256, delta 8 / 2048 =
// 1 / 256, so the lookup of x is x). Then the normal from a normal map (bump mode 1) in texture
// unit 1 or 0, its z recomputed or as sampled, rotated by the quaternion, for both colours.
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

constexpr uint32_t kTexture = 0x18040000, kNormalMap = 0x18050000;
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

constexpr uint32_t kConfig1D0 = 0xFF7EFFFF;  // CONFIG1: D0 on, everything else off

// The registers set, the draw not yet kicked off: lighting on, light 0 alone (NUM_LIGHTS 0),
// directional, one-sided, towards (0, 0, 1), specular0 white, specular1, diffuse and ambient 0;
// CONFIG0 0x80000400 (configuration 0), D0 on with input N . V (LUTINPUT_SELECT 2), abs on
// (LUTINPUT_ABS bit 1 clear), scale 1x; the identity table; stage 0
// RGB Replace of source 2, alpha Replace of texture 0; stages 1-5 pass it on. Five outputs: the
// position, the colour (texcoords), o2, the quaternion o3 = c0 and the view vector o4 = c1.
void setup(pica::Gpu& g, pipeline::Pipeline& p) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  put(g, 0x085, kTexture >> 3);
  put(g, 0x0C0, 0x0EE30E32);
  put(g, 0x0C2, 0);
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  put(g, 0x08F, 1);
  put(g, 0x1C6, 0);
  put(g, 0x1C0, 0);
  put(g, 0x1C2, 0);
  put(g, 0x1D9, 0x10);
  put(g, 0x1C3, 0x80000400);
  put(g, 0x1C4, kConfig1D0);
  put(g, 0x1D0, 0x02222220);
  put(g, 0x1D1, 2);
  put(g, 0x1D2, 0);
  for (uint32_t id = 0; id < 2; ++id) {
    put(g, pica::light_reg(id), 0x0FF3FCFF);
    put(g, pica::light_reg(id) + 1, 0);
    put(g, pica::light_reg(id) + 2, 0);
    put(g, pica::light_reg(id) + 3, 0);
    put(g, pica::light_reg(id) + 9, 1);
    put(g, pica::light_reg(id) + 4, 0);
    put(g, pica::light_reg(id) + 5, 0x3C00);  // float1.5.10 Z 1.0
  }
  put(g, 0x1D4, 1);
  put(g, 0x1C5, 0);  // table 0 (D0), entry 0
  for (uint32_t i = 0; i < 256; ++i) put(g, 0x1C8 + i % 8, 16 * i | 8u << 12);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                           f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), c(0), 0, 0),
                           f1(kMov, o(4), c(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 6, &d, 1);
  const uint32_t map[5] = {kMap[0], kMap[1], kMap[2], 0x07060504, 0x1F141312};
  config(g, 0, 0, 5, map);
}

// Texture unit 1 enabled, an 8x8 RGBA8 texture at kNormalMap, nearest, its coordinates texcoord1
// (o1, the vertex's texcoords, mapped to semantics 0x0E-0x0F in place of the colour, which no
// stage reads here).
void normal_map(pica::Gpu& g) {
  put(g, 0x080, 0x00011003);
  put(g, 0x092, 8u << 16 | 8);
  put(g, 0x093, 0);
  put(g, 0x094, 0);
  put(g, 0x095, kNormalMap >> 3);
  put(g, 0x096, pica::kTexRGBA8);
  const uint32_t map[5] = {kMap[0], 0x1F1F0F0E, kMap[2], 0x07060504, 0x1F141312};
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
  // What a draw that is not done leaves: the buffer cleared to 0x11 each by a lighting-off draw
  // of the plain texture (stage 0 Replace of texture 0), then compared.
  auto plain = [&p]() {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x08F, 0);
    put(g, 0x1C6, 1);
    put(g, 0x0C0, 0x00030003);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && all(0x40, 0x50, 0x60, 0x70));
  };

  // The normals and view vectors of the cases: k = sqrt(0.9) makes q = (0.3 / k, 0, k, 0) the
  // quaternion for N = (0.6, 0, 0.8); (0, 0, 1, 0) is N = (0, 0, 1). The view vectors are not
  // unit length: (0, 3, 4) is V^ = (0, 0.6, 0.8).
  const float k = sqrtf(0.9f);
  const float q6[4] = {0.3f / k, 0, k, 0}, qz[4] = {0, 0, 1, 0};
  const float v34[3] = {0, 3, 4}, vz[3] = {0, 0, 5}, vback[3] = {0, -6, -8};
  // V^ = (0, 0.6, -0.8) and (0, 0, -1): with L = (0, 0, 1) |H|^2 = 0.4 and 0.
  const float vgraze[3] = {0, 3, -4}, vanti[3] = {0, 0, -5};
  const struct {
    const char* what;
    uint32_t regs[6][2];  // {0, 0}: none
    const float *q, *view;
    uint8_t want[4];
  } drawn[] = {
      // N . V^ = 0.6 x 0 + 0.8 x 0.8 = 0.64: the identity's 0.64 x 255 = 163.2.
      {"D0 of N . V, abs on", {}, q6, v34, {163, 163, 163, 0x70}},
      // Abs off (LUTINPUT_ABS bit 1 set): the signed entry floor(128 x 0.64) = 81, fraction
      // 0.92: 81 / 256 + 0.92 / 256 = 0.32, 81.6.
      {"D0 of N . V, signed", {{0x1D0, 0x02222222}}, q6, v34, {82, 82, 82, 0x70}},
      // N = (0, 0, 1), V^ = (0, -0.6, -0.8): x = -0.8. Signed: entry floor(-102.4) = -103, as a
      // byte 153, fraction 0.6: 153.6 / 256 = 0.6, 153. Abs on, one-sided: max(x, 0) = 0, the
      // entry 0's value 0.
      {"D0 signed, x negative", {{0x1D0, 0x02222222}}, qz, vback, {153, 153, 153, 0x70}},
      {"D0 abs on, x negative: 0", {}, qz, vback, {0, 0, 0, 0x70}},
      // N . H^ (selector 0): H = V^ + L = (0, 0.6, 1.8), |H| = sqrt(3.6); N . H^ = 1.44 /
      // 1.8974 = 0.75895, 193.53.
      {"D0 of N . H", {{0x1D1, 0}}, q6, v34, {194, 194, 194, 0x70}},
      // V^ . H^ (selector 1): (0.36 + 1.44) / 1.8974 = 0.94868, 241.91.
      {"D0 of V . H", {{0x1D1, 1}}, q6, v34, {242, 242, 242, 0x70}},
      // L . N (selector 3): 0.8, 204.
      {"D0 of L . N", {{0x1D1, 3}}, q6, v34, {204, 204, 204, 0x70}},
      // Scale 0.5x (code 7): 0.32, 81.6; 2x (code 1): 1.28 clamps to 1.0.
      {"D0 scale 0.5x", {{0x1D2, 7}}, q6, v34, {82, 82, 82, 0x70}},
      {"D0 scale 2x", {{0x1D2, 1}}, q6, v34, {255, 255, 255, 0x70}},
      // D0 off (CONFIG1 bit 16 set): 1.0, specular0 R 0x80, G 0x40, B 0x20 as it is; the scale
      // code 7 not applied. Configuration 1, which has no D0: the same.
      {"D0 off: 1.0, unscaled",
       {{0x1C4, 0xFF7FFFFF}, {0x140, 0x08010020}, {0x1D2, 7}}, q6, v34, {0x80, 0x40, 0x20, 0x70}},
      {"configuration 1: no D0",
       {{0x1C3, 0x80000410}, {0x140, 0x08010020}}, q6, v34, {0x80, 0x40, 0x20, 0x70}},
      // Geometric factor 0 (LIGHT0_CONFIG bit 2): N = V^ = L = (0, 0, 1), D0 of 1.0 (entry 255,
      // fraction 1); H = (0, 0, 2), |H|^2 = 4, d = 1: G = 0.25, 63.75.
      {"geometric factor 0", {{0x149, 5}}, qz, vz, {64, 64, 64, 0x70}},
      // Geometric factor 1 (bit 3) on specular1 R 0x80, specular0 0: 0x80 x 0.25 = 32.
      {"geometric factor 1", {{0x149, 9}, {0x140, 0}, {0x141, 0x08000000}}, qz, vz,
       {32, 0, 0, 0x70}},
      // Specular1 B 0x66 adds unscaled, also lit from behind (L = (0, 0, -1): d = 0): specular0
      // 0. Clamp highlights (CONFIG0 bit 27) makes it 0 there.
      {"specular1 from behind",
       {{0x145, 0xBC00}, {0x140, 0}, {0x141, 0x66}}, qz, vz, {0, 0, 0x66, 0x70}},
      {"clamp highlights from behind",
       {{0x145, 0xBC00}, {0x140, 0}, {0x141, 0x66}, {0x1C3, 0x88000400}}, qz, vz,
       {0, 0, 0, 0x70}},
      // Clamp highlights where d = 0.8: nothing changes, 163.
      {"clamp highlights, lit", {{0x1C3, 0x88000400}}, q6, v34, {163, 163, 163, 0x70}},
      // Specular1 R 0x40 over D0 x white: R 0.64 + 0x40 / 255 = 0.89098, 227.2; G, B 163.
      {"specular1 over D0", {{0x141, 0x04000000}}, q6, v34, {227, 163, 163, 0x70}},
      // Light 1 too (NUM_LIGHTS 1), the same: 2 x 0.64 clamps to 1.0.
      {"two lights, clamped", {{0x1C2, 1}}, q6, v34, {255, 255, 255, 0x70}},
      // Light 1 alone in the permutation (0x1D9 = 1), its specular0 0x40, 0x20, 0x10:
      // x 0.64 = 40.96, 20.48, 10.24.
      {"light 1 by the permutation", {{0x1D9, 1}, {0x150, 0x04008010}}, q6, v34,
       {41, 20, 10, 0x70}},
      // Stage 0 RGB Add(source 1, source 2), light 0's diffuse 0x40 each: d = 0.8, 51.2 + 163.2
      // = 214.4. The diffuse colour stays out of the secondary colour.
      {"primary plus secondary", {{0x0C0, 0x0EE30E21}, {0x0C2, 2}, {0x142, 0x04010040}}, q6,
       v34, {214, 214, 214, 0x70}},
      // A table that is not the identity: the ends, the bounds and the delta sign.
      // Entry 163 value 0x800 (0.5), delta 0x100 (0.125) negative (bit 23): x = 0.64 is entry
      // 163, fraction 0.84: 0.5 - 0.105 = 0.395, 100.7 (the delta's sign in the GLSL).
      {"D0 entry with a negative delta",
       {{0x1C5, 163}, {0x1C8, 0x800 | 0x100u << 12 | 1u << 23}}, q6, v34, {101, 101, 101, 0x70}},
      // Abs on, x = -0.8: max(x, 0) = 0, entry 0 fraction 0; entry 0 value 0x400 (0.25), 63.75.
      // Without the max the fraction is -204.8 and the colour 0.
      {"D0 abs on, x negative: entry 0's value",
       {{0x1C5, 0}, {0x1C8, 0x400 | 8u << 12}}, qz, vback, {64, 64, 64, 0x70}},
      // Signed, x = -1 (N = (0, 0, 1), V^ = (0, 0, -1)): entry -128, byte 128, fraction 0;
      // entry 128 value 0x400 (0.25), entry 129 0xC00 (0.75), both delta 0: 63.75.
      {"D0 signed, x = -1: entry 128",
       {{0x1D0, 0x02222222}, {0x1C5, 128}, {0x1C8, 0x400}, {0x1C8, 0xC00}}, qz, vanti,
       {64, 64, 64, 0x70}},
      // Scale 8x (code 3) of specular0 0x10 each: 8 x 0.64 x 16 / 255 = 0.32125, 81.9; 0.25x
      // (code 6) of white: 0.16, 40.8.
      {"D0 scale 8x", {{0x1D2, 3}, {0x140, 0x01004010}}, q6, v34, {82, 82, 82, 0x70}},
      {"D0 scale 0.25x", {{0x1D2, 6}}, q6, v34, {41, 41, 41, 0x70}},
      // Geometric factor 1 with d = 1 and |H|^2 = 0.4: d / |H|^2 = 2.5, G = min(2.5, 1) = 1:
      // specular1 R 0x80 as it is, 128.
      {"geometric factor capped at 1", {{0x149, 9}, {0x140, 0}, {0x141, 0x08000000}}, qz, vgraze,
       {128, 0, 0, 0x70}},
      // V^ = -L: H = 0, |H|^2 = 0, G = 0 (the geometric factor's zero denominator) though d = 1.
      {"geometric factor 0 where H is 0", {{0x149, 9}, {0x140, 0}, {0x141, 0x08000000}}, qz,
       vanti, {0, 0, 0, 0x70}},
      // A geometric factor with D0 of L . N: the view vector read through H alone. N = V^ = L =
      // (0, 0, 1): G = 0.25, D0 1.0 (entry 255, fraction 1), 63.75.
      {"geometric factor, D0 of L . N", {{0x149, 5}, {0x1D1, 3}}, qz, vz, {64, 64, 64, 0x70}},
      // Light 1 (NUM_LIGHTS 1) with a light vector of length 0, taken as L^ = 0 (the ASSUMPTION
      // at a zero light vector in lighting.cpp): d = 0, H = V^, G = 0. Under clamp highlights
      // (d = 0) it adds nothing, light 0's 163 alone; -0 in every component and geometric
      // factor 0 (G = 0): the same.
      {"zero light vector, clamp highlights",
       {{0x1C2, 1}, {0x155, 0}, {0x1C3, 0x88000400}}, q6, v34, {163, 163, 163, 0x70}},
      {"zero light vector of -0, geometric factor 0",
       {{0x1C2, 1}, {0x154, 0x80008000}, {0x155, 0x8000}, {0x159, 5}}, q6, v34,
       {163, 163, 163, 0x70}},
      // D0 of N . H^ (selector 0): light 0 0.75895 x white, 193.53; light 1's H^ = V^, so its
      // N . H^ = N . V^ = 0.64, x specular0 0x40, 0x20, 0x10: 40.96, 20.48, 10.24.
      {"zero light vector, D0 of N . H",
       {{0x1C2, 1}, {0x155, 0}, {0x1D1, 0}, {0x150, 0x04008010}}, q6, v34, {234, 214, 204, 0x70}},
      // Source 1: light 0's diffuse 0x40 x d = 0.8, 51.2, plus light 1's ambient 0x08 each and
      // no diffuse term from its 0x80, 0x20, 0x80 (d = 0): 59.2.
      {"zero light vector, primary",
       {{0x0C0, 0x0EE30E31}, {0x142, 0x04010040}, {0x1C2, 1}, {0x152, 0x08008080}, {0x155, 0},
        {0x153, 0x00802008}}, q6, v34, {59, 59, 59, 0x70}},
  };
  for (const auto& t : drawn) {
    plain();
    pica::Gpu g;
    setup(g, p);
    for (const auto& r : t.regs)
      if (r[0] != 0) put(g, r[0], r[1]);
    uniform(g, 0, t.q[0], t.q[1], t.q[2], t.q[3]);
    uniform(g, 1, t.view[0], t.view[1], t.view[2], 1);
    // The reference: combiner_run() over lighting_colours() on the decoded combiner, rounded as
    // GL writes it.
    pica::Combiner c;
    const uint32_t got = pica::combiner_config(g, &c);
    if (got != pica::kNumRegs)
      printf("%s: 0x%03X %s\n", t.what, got, c.stop_why ? c.stop_why : "-");
    CHECK(got == pica::kNumRegs && c.lit);
    const float texel[3][4] = {{0x40 / 255.0f, 0x50 / 255.0f, 0x60 / 255.0f, 0x70 / 255.0f}};
    const float primary[4] = {0, 0, 0, 1};
    float lit[4], lit2[4], ref[4];
    pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                           c.lit_fr_lut, t.q, t.view, texel[0], lit, lit2);
    pica::combiner_run(c, primary, texel, ref, lit, lit2);
    bool same = true;
    for (uint32_t n = 0; n < 4; ++n) same &= uint8_t(ref[n] * 255.0f + 0.5f) == t.want[n];
    if (!same) printf("%s: combiner_run %f %f %f %f\n", t.what, ref[0], ref[1], ref[2], ref[3]);
    CHECK(same);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr &&
                    all(t.want[0], t.want[1], t.want[2], t.want[3]);
    if (!ok) printf("case: %s\n", t.what);
    CHECK(ok);
  }
  // The normal map (CONFIG0 bits 28-29 = 1). Its texel R 0xC0, G 0x80, B 0xFF: p = 2 c - 1 =
  // (0.50588, 0.00392, 1). Recomputed (bit 30 clear), p.z = sqrt(1 - 0.25592 - 0.00002) =
  // 0.86260; as sampled (bit 30 set), 1. Unit 0's texel 0x40, 0x50, 0x60: p = (-0.49804,
  // -0.37255, -0.24706), recomputed z = sqrt(1 - 0.24804 - 0.13879) = 0.78305. The quaternion
  // (0, 0, 0, 1) leaves p as it is; (0, 0, 1, 0), the quaternion for N = (0, 0, 1), turns it half
  // way about z: (-p.x, -p.y, p.z).
  fill(kNormalMap, 0xC0, 0x80, 0xFF, 0xFF);
  const float qid[4] = {0, 0, 0, 1}, qy[4] = {0, sqrtf(0.5f), 0, sqrtf(0.5f)};
  const struct {
    const char* what;
    uint32_t config0, select, light_xy, light_z, stage0, combine;
    const float* q;
    uint8_t want[4];
  } bumped[] = {
      // D0 of N . V with V^ = (0, 0, 1): p.z. 0.86260 x 255 = 219.96; as sampled 1.0 (entry
      // 255, fraction 1).
      {"normal map, z recomputed", 0x90400400, 2, 0, 0x3C00, 0x0EE30E32, 0, qid,
       {220, 220, 220, 0x70}},
      {"normal map, as sampled", 0xD0400400, 2, 0, 0x3C00, 0x0EE30E32, 0, qid,
       {255, 255, 255, 0x70}},
      // Unit 0 (bits 22-23 = 0), recomputed: 0.78305, 199.68.
      {"normal map in unit 0", 0x90000400, 2, 0, 0x3C00, 0x0EE30E32, 0, qid,
       {200, 200, 200, 0x70}},
      // L = (-1, 0, 0) (X 0xBC00), D0 of L . N: with the identity -p.x = -0.50588 is below 0,
      // so 0; turned by (0, 0, 1, 0), N.x = -0.50588 and L . N = 0.50588, 129.0.
      {"normal map, not turned", 0x90400400, 3, 0xBC00, 0, 0x0EE30E32, 0, qid, {0, 0, 0, 0x70}},
      {"normal map turned by the quaternion", 0x90400400, 3, 0xBC00, 0, 0x0EE30E32, 0, qz,
       {129, 129, 129, 0x70}},
      // q = (0, s, 0, s), 90 degrees about y (x and w both in play): q v q* takes p to (p.z,
      // p.y, -p.x); L = (1, 0, 0), D0 of L . N: 0.86260, 220. With the w terms' signs of q* v q
      // it would be (-p.z, p.y, p.x): 0.
      {"normal map turned about y", 0x90400400, 3, 0x3C00, 0, 0x0EE30E32, 0, qy,
       {220, 220, 220, 0x70}},
      // The primary colour from it too: stage 0 RGB Replace of source 1, light 0's diffuse
      // white towards (0, 0, 1): d = p.z = 0.86260, 220.
      {"normal map, primary colour", 0x90400400, 2, 0, 0x3C00, 0x0EE30E31, 0, qid,
       {220, 220, 220, 0x70}},
  };
  for (const auto& t : bumped) {
    plain();
    pica::Gpu g;
    setup(g, p);
    normal_map(g);
    put(g, 0x1C3, t.config0);
    put(g, 0x1D1, t.select);
    put(g, 0x144, t.light_xy);
    put(g, 0x145, t.light_z);
    put(g, 0x0C0, t.stage0);
    put(g, 0x0C2, t.combine);
    put(g, 0x142, 0x0FF3FCFF);
    uniform(g, 0, t.q[0], t.q[1], t.q[2], t.q[3]);
    uniform(g, 1, vz[0], vz[1], vz[2], 1);
    pica::Combiner c;
    const uint32_t got = pica::combiner_config(g, &c);
    if (got != pica::kNumRegs)
      printf("%s: 0x%03X %s\n", t.what, got, c.stop_why ? c.stop_why : "-");
    CHECK(got == pica::kNumRegs && c.lit && (c.lit_shape & pica::kLitBump));
    const float texel[3][4] = {{0x40 / 255.0f, 0x50 / 255.0f, 0x60 / 255.0f, 0x70 / 255.0f},
                               {0xC0 / 255.0f, 0x80 / 255.0f, 1, 1}};
    const float primary[4] = {0, 0, 0, 1};
    float lit[4], lit2[4], ref[4];
    pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                           c.lit_fr_lut, t.q, vz, texel[pica::lit_bump_unit(c.lit_shape)], lit,
                           lit2);
    pica::combiner_run(c, primary, texel, ref, lit, lit2);
    bool same = true;
    for (uint32_t n = 0; n < 4; ++n) same &= uint8_t(ref[n] * 255.0f + 0.5f) == t.want[n];
    if (!same) printf("%s: combiner_run %f %f %f %f\n", t.what, ref[0], ref[1], ref[2], ref[3]);
    CHECK(same);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr &&
                    all(t.want[0], t.want[1], t.want[2], t.want[3]);
    if (!ok) printf("case: %s\n", t.what);
    CHECK(ok);
  }
  // A normal-map texel with p.x^2 + p.y^2 > 1 (R, G 0xFF: p = (1, 1,
  // 0.00392)), z recomputed: sqrt(max(0, 1 - 2)) = 0, N = (1, 1, 0); D0 of N . V with V^ = (0, 0,
  // 1) is entry 0, 0. Without the max, z = 1 and the colour 255.
  // At an address of its own: the pipeline keeps the texture it decoded at kNormalMap.
  constexpr uint32_t kDiscMap = 0x18060000;
  fill(kDiscMap, 0xFF, 0xFF, 0x80, 0xFF);
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    normal_map(g);
    put(g, 0x095, kDiscMap >> 3);
    put(g, 0x1C3, 0x90400400);
    uniform(g, 0, qid[0], qid[1], qid[2], qid[3]);
    uniform(g, 1, vz[0], vz[1], vz[2], 1);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && c.lit);
    const float texel[3][4] = {{0x40 / 255.0f, 0x50 / 255.0f, 0x60 / 255.0f, 0x70 / 255.0f},
                               {1, 1, 0x80 / 255.0f, 1}};
    const float primary[4] = {0, 0, 0, 1};
    float lit[4], lit2[4], ref[4];
    pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                           c.lit_fr_lut, qid, vz, texel[1], lit, lit2);
    pica::combiner_run(c, primary, texel, ref, lit, lit2);
    if (ref[0] != 0) printf("normal map past the unit disc: combiner_run %f\n", ref[0]);
    CHECK(ref[0] == 0 && ref[1] == 0 && ref[2] == 0);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && all(0, 0, 0, 0x70);
    if (!ok) printf("case: normal map past the unit disc\n");
    CHECK(ok);
  }
  // The program of a lit draw depends on which output carries the
  // view vector (fshader::Cache's key). Six outputs, o4 = c1 = (0, 3, 4) and o5 = c2 = (0, -6,
  // -8): the view vector in o4 gives 163 (D0 of N . V = 0.64); then, in the same pipeline, in
  // o5 gives 0 (N . V^ = -0.64, abs on: 0). A program reused from the first would read o4: 163.
  plain();
  for (uint32_t at = 4; at <= 5; ++at) {
    pica::Gpu g;
    setup(g, p);
    const uint32_t code6[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                              f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), c(0), 0, 0),
                              f1(kMov, o(4), c(1), 0, 0), f1(kMov, o(5), c(2), 0, 0), kEnd};
    const uint32_t d = desc(kAll);
    load(g, code6, 7, &d, 1);
    const uint32_t map6[6] = {kMap[0],    kMap[1],
                              kMap[2],    0x07060504,
                              at == 4 ? 0x1F141312u : 0x1F1F1F1Fu,
                              at == 5 ? 0x1F141312u : 0x1F1F1F1Fu};
    config(g, 0, 0, 6, map6);
    uniform(g, 0, q6[0], q6[1], q6[2], q6[3]);
    uniform(g, 1, v34[0], v34[1], v34[2], 1);
    uniform(g, 2, vback[0], vback[1], vback[2], 1);
    go(g);
    const uint8_t want = at == 4 ? 163 : 0;
    const bool ok = g.status().stop == pica::Stop::kNone && all(want, want, want, 0x70);
    if (!ok) printf("case: view vector in o%u\n", at);
    CHECK(ok);
  }
  // A tangent map (bump mode 2): CONFIG0 by name and reason. The normal map in unit 1 while
  // TEXUNIT_CONFIG disables unit 1: the texture unit's register (texunit_config()).
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    normal_map(g);
    put(g, 0x1C3, 0xA0400400);
    go(g);
    const bool ok = line_is(g.status(), "pica: STOP LIGHTING_CONFIG0 (0x1C3) frame 0") &&
                    p.stop_case() != nullptr &&
                    strcmp(p.stop_case(),
                           "LIGHTING_CONFIG0 (0x1C3) selects a tangent map: not implemented") == 0 &&
                    all(0x40, 0x50, 0x60, 0x70);
    if (!ok) printf("case: tangent map: %s\n", p.stop_case() ? p.stop_case() : "-");
    CHECK(ok);
  }
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    normal_map(g);
    put(g, 0x080, 0x00011001);
    put(g, 0x1C3, 0x90400400);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP TEXUNIT_CONFIG (0x080) frame 0") &&
          all(0x40, 0x50, 0x60, 0x70));
  }
  // A D0 input of the spot direction (selector 4): its register, by name and reason; nothing
  // written.
  plain();
  {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x1D1, 4);
    go(g);
    const char kCase[] =
        "LIGHTING_LUTINPUT_SELECT (0x1D1) selects a D0 input of the spot direction or the "
        "tangent: not implemented";
    const bool ok = line_is(g.status(), "pica: STOP LIGHTING_LUTINPUT_SELECT (0x1D1) frame 0") &&
                    p.stop_case() != nullptr && strcmp(p.stop_case(), kCase) == 0 &&
                    all(0x40, 0x50, 0x60, 0x70);
    if (!ok) printf("case: selector 4: %s\n", p.stop_case() ? p.stop_case() : "-");
    CHECK(ok);
  }
  // The view vector not among the outputs (four outputs): the output map for N . V; L . N reads
  // no view vector and is drawn (204, as above). Each in a pipeline of its own, so that no
  // program of the five-output draws is in the cache.
  {
    targets::Targets tg2(vram);
    pipeline::Pipeline p2(tg2, vram, fcram);
    const uint32_t map[4] = {kMap[0], kMap[1], kMap[2], 0x07060504};
    pica::Gpu u;
    setup(u, p2);
    config(u, 0, 0, 4, map);
    put(u, 0x1D1, 3);
    uniform(u, 0, q6[0], q6[1], q6[2], q6[3]);
    go(u);
    CHECK(u.status().stop == pica::Stop::kNone && all(204, 204, 204, 0x70));
    pica::Gpu g;
    setup(g, p2);
    config(g, 0, 0, 4, map);
    uniform(g, 0, q6[0], q6[1], q6[2], q6[3]);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP SH_OUTMAP_O0 (0x050) frame 0") &&
          all(204, 204, 204, 0x70));
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("lighting_specular");
}
