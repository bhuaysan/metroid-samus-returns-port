// The fog's GLSL ES translation (runtime/pica/fog.h, replay/fshader.h) drawn by GL
// through the pipeline and compared with the reference evaluator fog_run() (whose results t_fog
// pins by hand): 200 fog tables drawn from a fixed seed, each on a quad over a 16x16 RGBA8
// target whose depth runs linearly across it between two random depths, half of them with Z
// flip; each pixel's colour within 1 of fog_run() at the depth of the pixel's centre. Then the
// program cache: a new table or colour is a uniform, fog on or off another program.
#include "egl.h"
#include "fog.h"
#include "glsl_test.h"
#include "pipeline.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
constexpr uint32_t kColour = 0x18020000;
// As g_fragment: two float x4 arrays (position v0, colour v1), a 16x16 RGBA8/D24S8 target, no
// depth test or write, the depth map off (depth = -z / w), stage 0 the primary colour, 1-5 pass.
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, kColour >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
    {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
    {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
    {0x041, 0x420000}, {0x043, 0x420000}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x0F00},
    {0x100, 0x00E40100}, {0x101, 0x01010000}, {0x0C0, 0x0EE00EE0}};
const uint16_t kQuad[6] = {0, 1, 2, 0, 2, 3};
const float kRgba[4] = {0.9f, 0.1f, 0.5f, 0.7f};

void setup(pica::Gpu& g, pipeline::Pipeline& p) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  config(g, 0, 0, 2, kMap);
}

// The quad, depth d0 at its left edge and d1 at its right (z = -depth, w = 1).
void quad(float d0, float d1) {
  const float q[4][8] = {{-1, -1, -d0, 1, kRgba[0], kRgba[1], kRgba[2], kRgba[3]},
                         {1, -1, -d1, 1, kRgba[0], kRgba[1], kRgba[2], kRgba[3]},
                         {1, 1, -d1, 1, kRgba[0], kRgba[1], kRgba[2], kRgba[3]},
                         {-1, 1, -d0, 1, kRgba[0], kRgba[1], kRgba[2], kRgba[3]}};
  memcpy(vram + (0x18010200 - pica::kVramPhysical), q, sizeof q);
}

// A random table: values 0..2047, each difference the next value minus this
// one, the last one's to a random end value.
void random_table(pica::Gpu& g) {
  int32_t v[129];
  for (int32_t& x : v) x = int32_t(rnd(2048));
  put(g, 0x0E6, 0);
  for (uint32_t i = 0; i < 128; ++i)
    put(g, 0x0E8, uint32_t(v[i]) << 13 | (uint32_t(v[i + 1] - v[i]) & 0x1FFF));
}

void go(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

bool close(uint8_t got, float want) {
  const int w = int(want * 255.0f + 0.5f);
  return got + 1 >= w && got <= w + 1;
}

// Every pixel of the colour buffer within 1 of fog_run() at its centre's depth.
bool fogged(const pica::Gpu& g, float d0, float d1) {
  pica::Fog f;
  CHECK(pica::fog_config(g, &f) == pica::kNumRegs);
  uint8_t px[16 * 16 * 4];
  glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
  for (uint32_t i = 0; i < 16 * 16; ++i) {
    const float t = (float(i % 16) + 0.5f) / 16.0f;
    float want[4] = {kRgba[0], kRgba[1], kRgba[2], kRgba[3]};
    pica::fog_run(f, d0 + (d1 - d0) * t, want);
    for (uint32_t k = 0; k < 4; ++k)
      if (!close(px[4 * i + k], want[k])) {
        printf("pixel %u channel %u: GL %u, reference %.4f (depth %.6f)\n", i, k, px[4 * i + k],
               want[k] * 255, d0 + (d1 - d0) * t);
        return false;
      }
  }
  return true;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  memcpy(vram + (0x18010100 - pica::kVramPhysical), kQuad, sizeof kQuad);
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  pica::Gpu g;
  setup(g, p);
  for (uint32_t t = 0; t < 200; ++t) {
    random_table(g);
    put(g, 0x0E1, rnd(1u << 24));
    put(g, 0x0E0, t % 2 ? 0x00010005 : 0x00000005);
    const float d0 = float(rnd(1001)) / 1000.0f, d1 = float(rnd(1001)) / 1000.0f;
    quad(d0, d1);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone);
    if (!fogged(g, d0, d1)) printf("table %u\n", t);
    CHECK(fogged(g, d0, d1));
  }
  // Tables, colours and Z flip are uniforms: one program for all 200 draws.
  CHECK(p.programs().size() == 1);
  // Fog off: the colour as the combiner gives it, from another program.
  put(g, 0x0E0, 0);
  go(g);
  CHECK(g.status().stop == pica::Stop::kNone && fogged(g, 0, 1) && p.programs().size() == 2);
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("fog_gl");
}
