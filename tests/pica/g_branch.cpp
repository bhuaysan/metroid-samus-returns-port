// The vertex shader's flow control in GLSL ES (runtime/pica/vsh.h) run by GL in a headless
// GLES 3.2 context and compared with the reference interpreter vsh_run(), which follows the
// 3dbrew shader page's stacks as written (t_flow pins it by hand): t_flow's program B with all
// 16 combinations of b0-b3 on vertices that take every path, then 300 programs of nested IFU,
// IFC, CMP and CALL drawn from a fixed seed, each run on 8 vertices.
#include "egl.h"
#include "glsl_test.h"

using namespace vt;

namespace {

const uint32_t kCodeB[] = {
    cmp(2, 5, c(0), v(0), 0), ifc(1, 1, 1, 5, 2),   call(12, 4),
    f1(kMov, o(0), c(1), 0, 0), kNop,               f1(kMov, o(0), c(2), 0, 0),
    kNop,                       ifu(3, 10, 1),      f1(kAdd, o(3), c(1), v(0), 0),
    kNop,                       f1(kMov, o(3), c(3), 0, 0), kEnd,
    f1(kMov, r(0), v(0), 0, 0), ifc(2, 1, 0, 15, 0), f1(kMov, o(2), c(3), 0, 0),
    f1(kMov, o(1), r(0), 0, 0)};

// A random structured program: main() then functions, each a block of statements; a statement
// is an arithmetic instruction, a CMP, an IFU or IFC with a body and maybe an else part, or a
// CALL of a function made later (so none calls itself). Every block ends with an arithmetic
// instruction, as a compiler places them (an IF or CALL last in a body is flow the translation
// stops at, t_flow).
struct Gen {
  uint32_t code[512], n = 0;
  uint32_t fixup[64], target[64], fixups = 0, functions = 0;
};

uint32_t plain() {
  static const uint32_t kOps[] = {kAdd, kDp3, kDp4, kMul, kMax, kMov, 0x38};
  const uint32_t op = kOps[rnd(7)];
  const uint32_t dst = rnd(2) ? o(rnd(7)) : r(rnd(8));
  auto src5 = []() { return rnd(2) ? v(rnd(4)) : r(rnd(8)); };
  auto src7 = []() { return rnd(2) ? c(rnd(96)) : rnd(2) ? v(rnd(4)) : r(rnd(8)); };
  return op == 0x38 ? mad(dst, src5(), src7(), src5(), rnd(32))
                    : f1(op, dst, src7(), src5(), rnd(32));
}

void block(Gen& g, uint32_t depth) {
  const uint32_t k = rnd(4) + 1;
  for (uint32_t s = 0; s < k && g.n < 400; ++s) {
    const uint32_t kind = rnd(depth < 3 ? 6 : 3);
    if (kind == 0) {
      g.code[g.n++] = cmp(rnd(6), rnd(6), rnd(2) ? c(rnd(96)) : v(rnd(4)), v(rnd(4)), rnd(32));
    } else if (kind <= 2) {
      g.code[g.n++] = plain();
    } else if (kind <= 4) {
      const uint32_t at = g.n++;
      block(g, depth + 1);
      const uint32_t d = g.n;
      if (rnd(2)) block(g, depth + 1);
      const uint32_t num = g.n - d;
      g.code[at] = kind == 3 ? ifu(rnd(4), d, num) : ifc(rnd(4), rnd(2), rnd(2), d, num);
    } else if (g.fixups < 64 && g.functions < 4) {
      g.fixup[g.fixups] = g.n++;
      g.target[g.fixups++] = g.functions++;
    }
  }
  g.code[g.n++] = plain();
}

void random_program(pica::Gpu& gpu) {
  Gen g;
  block(g, 0);
  g.code[g.n++] = kEnd;
  uint32_t start[4], num[4], done = 0;
  // Functions, each made after the blocks that call it; one may call another made later.
  while (done < g.functions) {
    start[done] = g.n;
    block(g, 1);
    num[done] = g.n - start[done];
    ++done;
  }
  for (uint32_t k = 0; k < g.fixups; ++k)
    g.code[g.fixup[k]] = call(start[g.target[k]], num[g.target[k]]);
  uint32_t d[32];
  for (uint32_t& x : d)
    x = desc(rnd(15) + 1, rnd(256), rnd(2), rnd(256), rnd(2), rnd(256), rnd(2));
  load(gpu, g.code, g.n, d, 32);
  for (uint32_t i = 0; i < 96; ++i) uniform(gpu, i, rndf(), rndf(), rndf(), rndf());
  config(gpu, 0, rnd(16), 7, kMap);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  vshader::Cache cache;

  // Program B: vertices that make cmp (true, true), (false, false), (true, false), (false, true),
  // under every value of b0-b3.
  const float in[4][16][4] = {{{2, 1, 0, 0}}, {{0, 5, 0, 0}}, {{2, 5, 0, 0}}, {{0, 1, 0, 0}}};
  for (uint32_t bools = 0; bools < 16; ++bools) {
    pica::Gpu g;
    const uint32_t d = desc(kAll);
    load(g, kCodeB, sizeof kCodeB / 4, &d, 1);
    uniform(g, 0, 1, 2, 3, 4);
    uniform(g, 1, 10, 10, 10, 10);
    uniform(g, 2, 20, 20, 20, 20);
    uniform(g, 3, 30, 30, 30, 30);
    config(g, 0, bools, 7, kMap);
    pica::VshConfig cfg;
    CHECK(pica::vsh_config(g, &cfg) == pica::kNumRegs);
    uint32_t shader, inputs;
    CHECK(cache.get(g, cfg, &shader, &inputs) == pica::kNumRegs && inputs == 1);
    float got[4][8][4];
    run_gl(shader, cfg, -1, 0, 4, in, got);
    CHECK(matches(g, cfg, -1, 0, 4, in, got));
    // The first vertex as t_flow works it out: o0 = c1, o3 = b3 ? c1 + v0 : c3.
    CHECK(got[0][0][0] == 10 && got[0][3][0] == (bools & 8 ? 12 : 30));
  }
  CHECK(cache.size() == 1);  // the bools are a uniform: one translation for all 16

  // 300 random programs; every one the translation takes is compared on 8 vertices.
  uint32_t taken = 0;
  for (uint32_t t = 0; t < 300; ++t) {
    pica::Gpu g;
    random_program(g);
    pica::VshConfig cfg;
    CHECK(pica::vsh_config(g, &cfg) == pica::kNumRegs);
    uint32_t shader, inputs;
    const uint32_t stop = cache.get(g, cfg, &shader, &inputs);
    float ins[8][16][4] = {};
    for (auto& vertex : ins)
      for (uint32_t reg = 0; reg < 4; ++reg)
        for (float& x : vertex[reg]) x = rnd(4) == 0 ? 0.0f : rndf();
    if (stop != pica::kNumRegs) continue;
    ++taken;
    float out[8][8][4];
    run_gl(shader, cfg, -1, 0, 8, ins, out);
    if (!matches(g, cfg, -1, 0, 8, ins, out)) printf("random program %u\n", t);
    CHECK(matches(g, cfg, -1, 0, 8, ins, out));
  }
  printf("%u of 300 random programs translated\n", taken);
  CHECK(taken >= 250);
  return pass("branch");
}
