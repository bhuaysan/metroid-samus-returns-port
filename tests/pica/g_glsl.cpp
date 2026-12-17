// The vertex shader's GLSL ES translation (runtime/pica/vsh.h, runtime/pica/replay/vshader.h)
// run by GL on programs we wrote, in a headless GLES 3.2 context, and compared with the
// reference interpreter vsh_run() (whose results t_shader pins by hand): transform feedback
// captures the outputs and gl_Position of each vertex. Program A of t_shader, then 200 programs
// drawn from a fixed seed. Also the shader cache.
#include "egl.h"
#include "glsl_test.h"

using namespace vt;

namespace {

// The program of t_shader (its words and descriptors again) with the position in o3,
// components swizzled: x <- o3.y, y <- o3.x, z <- o3.w, w <- o3.z.
const uint32_t kDescA[] = {desc(kAll),
                           desc(kAll, sel(3, 2, 1, 0)),
                           desc(kX | kZ, kXyzw, true),
                           desc(kAll, kXyzw, false, sel(1, 0, 3, 2)),
                           desc(kAll, sel(3, 3, 3, 3)),
                           desc(kX | kY),
                           desc(kAll, kXyzw, true, kXyzw, false, kXyzw, true),
                           desc(kAll, sel(3, 2, 1, 0), true),
                           desc(kX),
                           desc(kY)};
const uint32_t kCodeA[] = {
    f1(kMov, r(0), v(0), 0, 0),     f1(kAdd, r(1), c(0), r(0), 1), f1(kMul, o(0), c(1), v(1), 2),
    f1(kDp3, o(12), c(0), v(0), 0), f1(kDp4, o(1), c(2), v(1), 0), f1(kMax, o(2), c(1), v(1), 3),
    f1(kRcp, o(13), c(1), 0, 4),    f1(kRsq, o(14), c(3), 0, 5),   mad(o(3), v(1), c(2), r(0), 0),
    f1(kMova, 0, c(4), 0, 5),       f1(kMov, o(4), c(0), 0, 0, 1), f1(kMov, o(5), c(1), 0, 0, 2),
    f1(kMov, o(15), c(0), 0, 0, 2), f1(kMova, 0, c(5), 0, 8),      f1(kMov, o(6), c(3), 0, 0, 1),
    f1(kMova, 0, c(6), 0, 9),       f1(kMov, o(7), c(90), 0, 0, 2), f1(kMov, o(8), c(60), 0, 0, 2),
    f1(kMov, o(9), r(1), 0, 0, 1),  kNop, f1(kMov, o(10), v(0), 0, 7),
    mad(o(11), v(0), c(0), r(1), 6), kEnd, f1(kMov, o(12), v(1), 0, 0)};
const uint32_t kMapA[7] = {0x0B0A0908, 0x1F100D0C, 0x1F1F0F0E, 0x02030001,
                           0x1F1F1716, 0x07060504, 0x1F141312};

// A random arithmetic program: up to 16 instructions over v0-v3, r0-r7, c0-c95 and o0-o6, with
// random descriptors and address registers, then END.
void random_program(pica::Gpu& g) {
  static const uint32_t kOps[] = {kAdd, kDp3, kDp4, kMul, kMax, kRcp, kRsq, kMova, kMov, 0x38};
  uint32_t code[17], d[32];
  for (uint32_t& x : d) {
    const uint32_t mask = rnd(15) + 1;
    x = desc(mask, rnd(256), rnd(2), rnd(256), rnd(2), rnd(256), rnd(2));
  }
  const uint32_t n = rnd(16) + 1;
  auto src5 = []() { return rnd(2) ? v(rnd(4)) : r(rnd(8)); };
  auto src7 = []() { return rnd(3) == 0 ? v(rnd(4)) : rnd(3) == 0 ? r(rnd(8)) : c(rnd(96)); };
  auto dst = []() { return rnd(2) ? o(rnd(7)) : r(rnd(8)); };
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t op = kOps[rnd(10)];
    code[i] = op == 0x38 ? mad(dst(), src5(), src7(), src5(), rnd(32), rnd(3))
                         : f1(op, dst(), src7(), src5(), rnd(32), rnd(3));
  }
  code[n] = kEnd;
  load(g, code, n + 1, d, 32);
  for (uint32_t i = 0; i < 96; ++i) uniform(g, i, rndf(), rndf(), rndf(), rndf());
  config(g, 0, 0, 7, kMap);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // Program A on two vertices, depth map (-0.5, 0.25).
  vshader::Cache cache;
  pica::Gpu a;
  load(a, kCodeA, sizeof kCodeA / 4, kDescA, sizeof kDescA / 4);
  const float cs[7][4] = {{1, 2, 3, 4},      {0.5f, -1, 2, 8}, {10, 20, 30, 40}, {16, 0.25f, 0, 0},
                          {2.7f, -1.5f, 0, 0}, {200, 0, 0, 0},  {0, 40, 0, 0}};
  for (uint32_t i = 0; i < 7; ++i) uniform(a, i, cs[i][0], cs[i][1], cs[i][2], cs[i][3]);
  uniform(a, 60, 7, 7, 7, 7);
  uniform(a, 90, 9, 9, 9, 9);
  config(a, 0, 0, 7, kMapA);
  pica::VshConfig cfg;
  CHECK(pica::vsh_config(a, &cfg) == pica::kNumRegs);
  uint32_t shader = 0, inputs = 0;
  CHECK(cache.get(a, cfg, &shader, &inputs) == pica::kNumRegs && shader != 0 && inputs == 3);
  const float in[2][16][4] = {{{1, 2, 3, 4}, {2, 0.5f, -1, 4}},
                              {{-3, 0.25f, 8, 1}, {1, 1, -2, 0.5f}}};
  float got[2][8][4];
  run_gl(shader, cfg, -0.5f, 0.25f, 2, in, got);
  CHECK(matches(a, cfg, -0.5f, 0.25f, 2, in, got));
  // As worked out in t_shader: o0 = (-1, 0, 2, 0), o3 = (21, 12, -27, 164), so the position is
  // (12, 21, -2 * 0.5 * 164 + (0.5 - 1) * -27, -27) = (12, 21, -150.5, -27).
  CHECK(got[0][0][0] == -1 && got[0][0][2] == 2 && got[0][7][0] == 12 && got[0][7][1] == 21);
  CHECK(got[0][7][2] == -150.5f && got[0][7][3] == -27);

  // The cache: the same program and configuration again is the same shader; a changed
  // descriptor, or another entry point, is translated again.
  uint32_t again = 0;
  CHECK(cache.get(a, cfg, &again, &inputs) == pica::kNumRegs);
  CHECK(again == shader && cache.size() == 1);
  uniform(a, 0, 5, 5, 5, 5);
  CHECK(pica::vsh_config(a, &cfg) == pica::kNumRegs);
  CHECK(cache.get(a, cfg, &again, &inputs) == pica::kNumRegs);
  CHECK(again == shader && cache.size() == 1);
  put(a, 0x2D5, 9);
  put(a, 0x2D6, desc(kZ));
  CHECK(pica::vsh_config(a, &cfg) == pica::kNumRegs);
  CHECK(cache.get(a, cfg, &again, &inputs) == pica::kNumRegs);
  CHECK(again != shader && cache.size() == 2);
  put(a, 0x2BA, 0x7FFF0001);
  CHECK(pica::vsh_config(a, &cfg) == pica::kNumRegs);
  CHECK(cache.get(a, cfg, &again, &inputs) == pica::kNumRegs && cache.size() == 3);

  // 200 random programs, 4 vertices each, depth maps from the same seed.
  for (uint32_t t = 0; t < 200; ++t) {
    pica::Gpu g;
    random_program(g);
    CHECK(pica::vsh_config(g, &cfg) == pica::kNumRegs);
    CHECK(cache.get(g, cfg, &shader, &inputs) == pica::kNumRegs);
    float ins[4][16][4] = {};
    for (auto& vertex : ins)
      for (uint32_t reg = 0; reg < 4; ++reg)
        for (float& x : vertex[reg]) x = rndf();
    const float scale = rndf(), offset = rndf();
    float out[4][8][4];
    run_gl(shader, cfg, scale, offset, 4, ins, out);
    if (!matches(g, cfg, scale, offset, 4, ins, out)) printf("random program %u\n", t);
    CHECK(matches(g, cfg, scale, offset, 4, ins, out));
  }

  return pass("glsl");
}
