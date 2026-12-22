// Positional lights and their distance attenuation through the renderer (runtime/pica/
// lighting.h, replay/pipeline.cpp): a positional light's vector is L = P + view and its distance
// d = |L|; with its attenuation on (CONFIG1 bit 24 + id clear) every term of the light is scaled
// by DA(clip(bias + scale x d, 0, 1)), DA the light's table (16 + id), bias and scale float1.7.12
// (GPUREG_LIGHTi_ATTENUATION_BIAS, _SCALE, 3dbrew GPU/Internal Registers). The pixels are compared
// with that formula computed here, and with combiner_run() over lighting_colours(). The setup is
// g_lighting_specular's, light 0 positional with a white diffuse colour, N = (0, 0, 1), and the
// identity as DA0 (entry i: value i / 256, delta 1 / 256, so the lookup of x is x).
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

// A float as float1.7.12: sign bit 19, exponent bits 12-18 biased by 63, mantissa bits 0-11.
uint32_t f20(float v) {
  if (v == 0) return 0;
  int e = 0;
  const float m = frexpf(fabsf(v), &e);  // m in [0.5, 1)
  return (v < 0 ? 1u << 19 : 0u) | uint32_t(e - 1 + 63) << 12 | (uint32_t(m * 8192.0f) & 0xFFF);
}

// A float as float1.5.10 (the light vector's components), for values it holds exactly.
uint32_t f16(float v) {
  if (v == 0) return 0;
  int e = 0;
  const float m = frexpf(fabsf(v), &e);
  return (v < 0 ? 0x8000u : 0u) | uint32_t(e - 1 + 15) << 10 | (uint32_t(m * 2048.0f) & 0x3FF);
}

constexpr uint32_t kOn = 0xFE7FFFFF;   // CONFIG1: light 0's attenuation on, everything else off
constexpr uint32_t kOff = 0xFF7FFFFF;  // nothing on

void table(pica::Gpu& g, uint32_t n, bool falling) {
  put(g, 0x1C5, n << 8);
  for (uint32_t i = 0; i < 256; ++i)  // identity, or 1 - i / 256 with a negative delta
    put(g, 0x1C8 + i % 8,
        falling ? (i == 0 ? 0xFFFu : 4096 - 16 * i) | 8u << 12 | 1u << 23 : 16 * i | 8u << 12);
}

// Lighting on, light 0 alone, positional at (0, 0, 2), diffuse white, attenuation on with bias 0
// and scale 0.25; stage 0 RGB Replace of source 1, alpha Replace of texture 0. Outputs: position,
// colour (texcoords), o2, the quaternion o3 = c0 and the view vector o4 = c1.
void setup(pica::Gpu& g, pipeline::Pipeline& p) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  put(g, 0x085, kTexture >> 3);
  put(g, 0x0C0, 0x0EE30E31);
  put(g, 0x0C2, 0);
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  put(g, 0x08F, 1);
  put(g, 0x1C6, 0);
  put(g, 0x1C0, 0);
  put(g, 0x1C2, 0);
  put(g, 0x1D9, 0x10);
  put(g, 0x1C3, 0x80000400);
  put(g, 0x1C4, kOn);
  put(g, 0x1D0, 0);
  put(g, 0x1D1, 3);  // D0 of L . N
  put(g, 0x1D2, 0);
  for (uint32_t id = 0; id < 2; ++id) {
    const uint32_t b = pica::light_reg(id);
    put(g, b, 0);
    put(g, b + 1, 0);
    put(g, b + 2, 0x0FF3FCFF);
    put(g, b + 3, 0);
    put(g, b + 4, 0);
    put(g, b + 5, f16(2));
    put(g, b + 9, 0);  // positional
    put(g, b + 10, f20(0));
    put(g, b + 11, f20(0.25f));
  }
  put(g, 0x1D4, 1);
  table(g, 16, false);
  table(g, 17, false);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                           f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), c(0), 0, 0),
                           f1(kMov, o(4), c(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 6, &d, 1);
  const uint32_t map[5] = {kMap[0], kMap[1], kMap[2], 0x07060504, 0x1F141312};
  config(g, 0, 0, 5, map);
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

void go(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

// combiner_run()'s colour for the draw's registers, rounded as GL writes it.
bool reference(const pica::Gpu& g, const float q[4], const float view[3], uint8_t want[4]) {
  pica::Combiner c;
  const uint32_t got = pica::combiner_config(g, &c);
  if (got != pica::kNumRegs) {
    printf("0x%03X %s\n", got, c.stop_why ? c.stop_why : "-");
    return false;
  }
  const float texel[3][4] = {{0x40 / 255.0f, 0x50 / 255.0f, 0x60 / 255.0f, 0x70 / 255.0f}};
  const float primary[4] = {0, 0, 0, 1};
  float lit[4], lit2[4], ref[4];
  pica::lighting_colours(c.lit_shape, c.lit_primary, c.lit_light, c.lit_spec, c.lit_lut,
                         c.lit_fr_lut, q, view, texel[0], lit, lit2, c.lit_atten, c.lit_da_lut);
  pica::combiner_run(c, primary, texel, ref, lit, lit2);
  for (uint32_t n = 0; n < 4; ++n) want[n] = uint8_t(ref[n] * 255.0f + 0.5f);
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
  auto plain = [&p]() {
    pica::Gpu g;
    setup(g, p);
    put(g, 0x08F, 0);
    put(g, 0x1C6, 1);
    put(g, 0x0C0, 0x00030003);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && all(0x40, 0x50, 0x60, 0x70));
  };
  const float qz[4] = {0, 0, 1, 0};
  // view = (0, 0, 1): the fragment is at (0, 0, -1), a light at (0, 0, z) at distance z + 1 along
  // N, so L . N = 1 and V . N = 1.
  const float view[3] = {0, 0, 1};
  struct Case {
    const char* what;
    uint32_t regs[6][2];  // {0, 0}: none
    float z, bias, scale;
    uint8_t want[3];      // by hand: 255 x colour x DA(clip(bias + scale x (z + 1), 0, 1))
  } cases[] = {
      // d = 1.25, x = 0.3125: 79.7. d = 3, x = 0.75: 191.25. d = 3.5, x = 0.875: 223.1.
      {"near", {}, 0.25f, 0, 0.25f, {80, 80, 80}},
      {"middle", {}, 2, 0, 0.25f, {191, 191, 191}},
      {"far", {}, 2.5f, 0, 0.25f, {223, 223, 223}},
      // A falling line: bias 1, scale -0.25: 1 - 0.75 = 0.25, 63.75.
      {"bias 1, negative scale", {}, 2, 1, -0.25f, {64, 64, 64}},
      // bias + scale x d above 1 reads the table at 1 (entry 255, fraction 1), below 0 at 0.
      {"clamped above", {}, 16, 0, 0.25f, {255, 255, 255}},
      {"clamped below", {}, 2, -1, 0.25f, {0, 0, 0}},
      // The table falling (1 - x): x = 0.75 reads 0.25.
      {"the table's values", {{0x1C5, 16u << 8}}, 2, 0, 0.25f, {64, 64, 64}},
      // Attenuation off: the positional light unscaled.
      {"attenuation off", {{0x1C4, kOff}}, 2, 0, 0.25f, {255, 255, 255}},
      // The ambient colour of the light is scaled with its diffuse: (0x40 / 255) x 0.75 = 48,
      // the global ambient 0x20 is not: 32.
      {"ambient", {{0x142, 0}, {0x143, 0x04010040}}, 2, 0, 0.25f, {48, 48, 48}},
      {"global ambient", {{0x142, 0}, {0x143, 0x04010040}, {0x1C0, 0x02008020}}, 2, 0, 0.25f,
       {80, 80, 80}},
      // Source 2 (stage 0 RGB Replace of source 2): specular0 0x80, 0x40, 0x20, D0 off (1.0),
      // specular1 0: x 0.75 = 96, 48, 24.
      {"specular", {{0x0C0, 0x0EE30E32}, {0x140, 0x08010020}, {0x142, 0}}, 2, 0, 0.25f,
       {96, 48, 24}},
      // Two lights sharing their table's contents, each attenuated by its own bias and scale:
      // 0x40 x 0.75 + 0x40 x 0.25 = 0x40, 64.
      {"two lights",
       {{0x1C2, 1}, {0x142, 0x04010040}, {0x152, 0x04010040}, {0x1C4, 0xFC7FFFFF},
        {0x15A, 0}, {0x15B, 0}}, 2, 0, 0.25f, {64, 64, 64}},
  };
  for (Case& t : cases) {
    plain();
    pica::Gpu g;
    setup(g, p);
    put(g, pica::light_reg(0) + 5, f16(t.z));
    put(g, pica::light_reg(0) + 10, f20(t.bias));
    put(g, pica::light_reg(0) + 11, f20(t.scale));
    for (const auto& r : t.regs)
      if (r[0] != 0) put(g, r[0], r[1]);
    if (strcmp(t.what, "the table's values") == 0) table(g, 16, true);
    if (strcmp(t.what, "two lights") == 0) {  // light 1 at 0.25: bias 0.25, scale 0
      put(g, pica::light_reg(1) + 10, f20(0.25f));
      put(g, pica::light_reg(1) + 11, f20(0));
    }
    uniform(g, 0, qz[0], qz[1], qz[2], qz[3]);
    uniform(g, 1, view[0], view[1], view[2], 1);
    uint8_t ref[4];
    CHECK(reference(g, qz, view, ref));
    const bool same = ref[0] == t.want[0] && ref[1] == t.want[1] && ref[2] == t.want[2];
    if (!same) printf("%s: combiner_run %u %u %u\n", t.what, ref[0], ref[1], ref[2]);
    CHECK(same);
    go(g);
    const bool ok = g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr &&
                    all(t.want[0], t.want[1], t.want[2], 0x70);
    if (!ok) printf("case: %s\n", t.what);
    CHECK(ok);
  }
  // Per fragment: the view vector from the colour attribute, (u, v, 0) over the quad, and the
  // light at (0, 0, 2): L = (u, v, 2), d = |L|, L . N = 2 / d, the colour 2 / d x clip(1.5 -
  // 0.5 d). Every pixel within 1 of the formula at its centre.
  {
    plain();
    pica::Gpu g;
    setup(g, p);
    put(g, pica::light_reg(0) + 10, f20(1.5f));
    put(g, pica::light_reg(0) + 11, f20(-0.5f));
    const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                             f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), c(0), 0, 0),
                             f1(kMov, o(4), v(1), 0, 0), kEnd};
    const uint32_t d = desc(kAll);
    load(g, code, 6, &d, 1);
    uniform(g, 0, qz[0], qz[1], qz[2], qz[3]);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && p.stop_case() == nullptr);
    uint8_t px[16 * 16 * 4];
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
    uint32_t bad = 0, lowest = 255, highest = 0;
    for (uint32_t y = 0; y < 16; ++y)
      for (uint32_t x = 0; x < 16; ++x) {
        const float u = (x + 0.5f) / 16, w = (y + 0.5f) / 16;
        const float dist = sqrtf(u * u + w * w + 4);
        float a = 1.5f - 0.5f * dist;
        a = a < 0 ? 0 : a > 1 ? 1 : a;
        const int want = int(255 * 2 / dist * a + 0.5f);
        const int got = px[4 * (16 * y + x)];
        if (got < want - 1 || got > want + 1) ++bad;
        lowest = uint32_t(got) < lowest ? uint32_t(got) : lowest;
        highest = uint32_t(got) > highest ? uint32_t(got) : highest;
      }
    if (bad != 0) printf("per fragment: %u pixels off, %u..%u\n", bad, lowest, highest);
    CHECK(bad == 0 && highest - lowest > 30);
  }
  // What is not implemented stops by name, and draws nothing.
  {
    const struct {
      uint32_t regs[3][2];
      const char *line, *why;  // the STOP line, the case with its reason
    } stops[] = {
        {{{0x149, 1}}, "pica: STOP LIGHTING_CONFIG1 (0x1C4) frame 0",
         "LIGHTING_CONFIG1 (0x1C4) enables distance attenuation: not implemented"},
        {{{0x14A, 0x7F000}}, "pica: STOP LIGHT0_ATTENUATION_BIAS (0x14A) frame 0",
         "LIGHT0_ATTENUATION_BIAS (0x14A) is infinite or NaN"},
        {{{0x14B, 0x7F000}}, "pica: STOP LIGHT0_ATTENUATION_SCALE (0x14B) frame 0",
         "LIGHT0_ATTENUATION_SCALE (0x14B) is infinite or NaN"},
    };
    for (const auto& s : stops) {
      plain();
      pica::Gpu g;
      setup(g, p);
      for (const auto& r : s.regs)
        if (r[0] != 0) put(g, r[0], r[1]);
      uniform(g, 0, qz[0], qz[1], qz[2], qz[3]);
      uniform(g, 1, view[0], view[1], view[2], 1);
      go(g);
      const bool ok = line_is(g.status(), s.line) && p.stop_case() != nullptr &&
                      strcmp(p.stop_case(), s.why) == 0;
      if (!ok) printf("not stopped as %s: %s\n", s.why, p.stop_case() ? p.stop_case() : "-");
      CHECK(ok && all(0x40, 0x50, 0x60, 0x70));
      p.forget_gl_state();
    }
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("lighting_point");
}
