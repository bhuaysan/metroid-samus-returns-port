// MIN, CALLU, CALLC, LOOP and a LOOP inside a CALL in the reference interpreter vsh_run() and
// run by GL through vsh_glsl(), the two outputs compared: each result is worked out by hand
// from 3dbrew GPU/Shader Instruction Set (MIN, CALLU, CALLC, LOOP, "Conditions", "Control
// Flow", saved at https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set), and the INT
// registers from 3dbrew GPU/Internal Registers (GPUREG_SH_INTUNIFORM_Ii).
#include "egl.h"
#include "glsl_test.h"

using namespace vt;

namespace {

const uint32_t kD[] = {desc(kAll)};

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  vshader::Cache cache;

  auto through_gl = [&cache](pica::Gpu& g, const float (*in)[16][4], uint32_t n,
                             float (*got)[8][4]) {
    pica::VshConfig cfg;
    CHECK(pica::vsh_config(g, &cfg) == pica::kNumRegs);
    uint32_t shader, inputs;
    CHECK(cache.get(g, cfg, &shader, &inputs) == pica::kNumRegs);
    run_gl(shader, cfg, -1, 0, n, in, got);
    CHECK(matches(g, cfg, -1, 0, n, in, got));
  };
  const float one[1][16][4] = {{{1, 2, 3, 4}}};
  const float in_a[1][16][4] = {{{2, 1, 0, 0}}};
  float got[1][8][4];

  // MIN with a negated and swizzled source: min(-c1.wzyx, v0) = min((-8, -2, 1, -0.5),
  // (1, 2, 3, 4)) = (-8, -2, 1, -0.5).
  {
    pica::Gpu g;
    const uint32_t code[] = {f1(kMin, o(0), c(1), v(0), 0), kEnd};
    const uint32_t d[] = {desc(kAll, sel(3, 2, 1, 0), true)};
    load(g, code, 2, d, 1);
    uniform(g, 1, 0.5f, -1, 2, 8);
    config(g, 0, 0, 7, kMap);
    through_gl(g, one, 1, got);
    CHECK(got[0][0][0] == -8 && got[0][0][1] == -2 && got[0][0][2] == 1 &&
          got[0][0][3] == -0.5f);
  }

  // CALLU b3: the function [4, 7) runs when b3 is set, else nothing.
  const uint32_t code_callu[] = {
      callu(3, 4, 3),                  f1(kMov, o(1), c(1), 0, 0), kEnd,
      kNop,                            f1(kMov, o(0), c(1), 0, 0), f1(kAdd, o(2), c(1), v(0), 0),
      kNop};
  for (uint32_t k = 0; k < 2; ++k) {
    pica::Gpu g;
    load(g, code_callu, 7, kD, 1);
    uniform(g, 0, 1, 2, 3, 4);
    uniform(g, 1, 10, 10, 10, 10);
    config(g, 0, k == 0 ? 0x8 : 0, 7, kMap);
    through_gl(g, in_a, 1, got);
    const bool taken = k == 0;
    CHECK(got[0][0][0] == (taken ? 10 : 0));
    CHECK(got[0][1][0] == 10);
    CHECK(got[0][2][0] == (taken ? 12 : 0) && got[0][2][1] == (taken ? 11 : 0));
  }

  // CALLC CONDOP X REFX 1: the function [5, 8) runs when cmp.x (<) is true.
  const uint32_t code_callc[] = {
      cmp(2, 5, c(0), v(0), 0),      callc(2, 1, 0, 5, 3), f1(kMov, o(1), c(1), 0, 0),
      kEnd,                          kNop,                  f1(kMov, o(0), c(1), 0, 0),
      f1(kAdd, o(2), c(1), v(0), 0), kNop};
  const float in_true[1][16][4] = {{{2, 1, 0, 0}}};
  const float in_false[1][16][4] = {{{0, 5, 0, 0}}};
  for (uint32_t k = 0; k < 2; ++k) {
    pica::Gpu g;
    load(g, code_callc, 8, kD, 1);
    uniform(g, 0, 1, 2, 3, 4);
    uniform(g, 1, 10, 10, 10, 10);
    config(g, 0, 0, 7, kMap);
    through_gl(g, k == 0 ? in_true : in_false, 1, got);
    const bool taken = k == 0;
    CHECK(got[0][0][0] == (taken ? 10 : 0));
    CHECK(got[0][1][0] == 10);
    CHECK(got[0][2][0] == (taken ? 12 : 0) && got[0][2][1] == (taken ? 11 : 0));
  }

  // LOOP: INT0.x = 2 (three iterations), aL = 1 + k * 2, indexing c11, c13, c15 = 10, 20, 30.
  {
    pica::Gpu g;
    const uint32_t code[] = {loop(0, 2), f1(kMov, r(1), c(10), 0, 0, 3),
                             f1(kAdd, r(0), r(0), r(1), 0), f1(kMov, o(0), r(0), 0, 0), kEnd};
    load(g, code, 5, kD, 1);
    const uint32_t at[6] = {10, 11, 12, 13, 14, 15};
    const float val[6] = {0, 10, 0, 20, 0, 30};
    for (uint32_t k = 0; k < 6; ++k) uniform(g, at[k], val[k], val[k], val[k], val[k]);
    int_uniform(g, 0, 2, 1, 2);
    config(g, 0, 0, 7, kMap);
    through_gl(g, one, 1, got);
    CHECK(got[0][0][0] == 60 && got[0][0][1] == 60 && got[0][0][2] == 60 &&
          got[0][0][3] == 60);
  }

  // A LOOP inside a CALL, its target the function's second-to-last instruction: INT1.x = 2,
  // aL = 1 + k, indexing c21, c22, c23 = 3, 4, 5; the function returns after the loop and the
  // NOP that follows its target.
  {
    pica::Gpu g;
    const uint32_t code[] = {
        call(8, 4), f1(kMov, o(0), r(0), 0, 0), kEnd,
        kNop,       kNop,                       kNop,
        kNop,       kNop,                       loop(1, 10),
        f1(kMov, r(1), c(20), 0, 0, 3),         f1(kAdd, r(0), r(0), r(1), 0),
        kNop};
    load(g, code, 12, kD, 1);
    const uint32_t at[4] = {20, 21, 22, 23};
    const float val[4] = {0, 3, 4, 5};
    for (uint32_t k = 0; k < 4; ++k) uniform(g, at[k], val[k], val[k], val[k], val[k]);
    int_uniform(g, 1, 2, 1, 1);
    config(g, 0, 0, 7, kMap);
    through_gl(g, one, 1, got);
    CHECK(got[0][0][0] == 12 && got[0][0][1] == 12 && got[0][0][2] == 12 &&
          got[0][0][3] == 12);
  }
  return pass("vsh_ops");
}
