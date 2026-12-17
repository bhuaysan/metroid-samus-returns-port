// Edge cases for the renderer's slots (runtime/pica/replay/pipeline.h, the default;
// kLeverSingle set is the single held draw), with g_slots.cpp's harness (copied, plus a per-draw
// DEPTH_COLOR_MASK). Each case draws one sequence through a Pipeline that draws every draw when
// it comes and through one with the slots, and compares the colour buffers pixel for pixel:
// - more holes than one list holds (Pipeline::kPoolMax): the list runs in the middle of a draw
//   (open_slot), and the uniform ring wraps while the list runs (draw_hole, write_instances);
// - a slot kept open (its kind not full) across that run: the run made its hole, so a repeat
//   after it must be drawn anew, not added to a hole that has run;
// - a draw between that writes only some colour channels, or has the depth test off: it does
//   not commute, so a repeat after it is not drawn before it.
#include <GLES3/gl32.h>
#include <stdlib.h>
#include <string.h>

#include "egl.h"
#include "pipeline.h"
#include "vsh_test.h"
#include "vshader.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
constexpr uint32_t kColour = 0x18020000, kDepth = 0x18100000, kW = 240, kH = 320;
constexpr uint32_t kKinds = 6;  // vertex arrays at 0x18010200 + 0x100 * kind
const float kPalette[kKinds][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1},
                                   {1, 1, 0, 1}, {0, 1, 1, 1}, {1, 0, 1, 1}};

uint32_t f24(float f) {
  uint32_t b;
  memcpy(&b, &f, 4);
  if ((b & 0x7FFFFFFF) == 0) return 0;
  return (b >> 31) << 23 | (((b >> 23) & 0xFF) - 127 + 63) << 16 | ((b >> 7) & 0xFFFF);
}

// Kind k's quad: clip x [x0, x1], y [y0, y1], z -0.5, w 1 (depth -z / w = 0.5, DEPTHMAP
// transform off), its colour from the palette. The indices are the kinds' common ones.
void quad(uint32_t kind, float x0, float x1, float y0, float y1) {
  const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
  const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
  float vertex[4][8];
  for (uint32_t k = 0; k < 4; ++k) {
    const float* p = kPalette[kind];
    const float vx[8] = {xs[k], ys[k], -0.5f, 1, p[0], p[1], p[2], p[3]};
    memcpy(vertex[k], vx, sizeof vx);
  }
  memcpy(vram + (0x18010100 - pica::kVramPhysical), index, sizeof index);
  memcpy(vram + (0x18010200 + 0x100 * kind - pica::kVramPhysical), vertex, sizeof vertex);
}
void quads() {
  for (uint32_t k = 0; k < kKinds; ++k)
    quad(k, -1.0f + 4.25f / 120.0f, -1.0f + 12.25f / 120.0f, -1.0f + 4.25f / 160.0f,
         -1.0f + 12.25f / 160.0f);
}

// g_repeats' setup (ADD o0, c20, v0; MOV o1, v1) with the depth test and blend of the case.
void setup(pica::Gpu& g, pipeline::Pipeline& p, uint32_t depth_mask, uint32_t blend,
           uint32_t alpha_test) {
  const uint32_t regs[][2] = {
      {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | (kH - 1) << 12 | kW},
      {0x06E, 1u << 24 | (kH - 1) << 12 | kW}, {0x11D, kColour >> 3}, {0x11C, kDepth >> 3},
      {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
      {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
      {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
      {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
      {0x041, f24(float(kW) / 2)}, {0x043, f24(float(kH) / 2)}, {0x04C, 0}, {0x06D, 1},
      {0x107, depth_mask}, {0x100, 0x00E40100}, {0x101, blend}, {0x104, alpha_test}};
  g.set_renderer(&p);
  for (const auto& r : regs) put(g, r[0], r[1]);
  const uint32_t code[] = {f1(kAdd, o(0), c(20), v(0), 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  config(g, 0, 0, 2, kMap);
}

// DEPTH_COLOR_MASK (0x107): test on, function, RGBA written, depth write.
constexpr uint32_t depth_mask(uint32_t func, bool write) {
  return 1u | func << 4 | 0xFu << 8 | (write ? 1u << 12 : 0u);
}
constexpr uint32_t kLess = depth_mask(4, true), kLessEqual = depth_mask(5, true);
// BLEND_FUNC: One, Zero (opaque); Subtract on both halves with One, One (s - d: the order shows).
constexpr uint32_t kOpaque = 0x01010000, kBlendSub = 0x11110101;

// A step: draw kind `kind` moved by c20 = (dx, dy, dz) - or, for kind kRead, a read of the colour
// buffer's memory (a flush point), for kind kRewrite kind 0's vertices written anew, one cell up.
constexpr uint32_t kRead = 100, kRewrite = 101;
// `blend`: BLEND_FUNC for this draw (0: the run's). With the run's `constant`, the colour is
// the last combiner stage's constant (TEXENV5, source Constant, Replace), the kind's from the
// palette - a value of the fragment stage's uniforms (pica_const), one program for all kinds.
struct Step {
  uint32_t kind;
  float dx, dy, dz;
  uint32_t blend = 0;
  uint32_t mask = 0;  // DEPTH_COLOR_MASK (0x107) for this draw (0: the run's)
};

struct Result {
  uint8_t* px;
  uint64_t joined, calls;
  bool ok;
};

// The steps drawn: with `slots` through a pipeline that holds repeats with the slots (the
// default), else each draw drawn when it comes (kLeverSingle, nothing held).
Result run(bool slots, const Step* steps, uint32_t n, uint32_t depth = kLess,
           uint32_t blend = kOpaque, uint32_t alpha_test = 0, bool constant = false) {
  quads();
  memset(vram + (kColour - pica::kVramPhysical), 0, size_t(kW) * kH * 4);
  memset(vram + (kDepth - pica::kVramPhysical), 0xFF, size_t(kW) * kH * 4);  // depth 1: far
  pipeline::levers = slots ? 0 : pipeline::kLeverSingle;
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  if (slots) p.hold_repeats();
  pica::Gpu g;
  setup(g, p, depth, blend, alpha_test);
  if (constant) put(g, 0x0F8, 0x000E000E);  // TEXENV5 sources: Constant (RGB and alpha)
  Result r = {nullptr, 0, 0, true};
  for (uint32_t i = 0; i < n && r.ok; ++i) {
    const Step& s = steps[i];
    if (s.kind == kRead) {
      put(g, 0x111, 1);
      r.ok = g.status().stop == pica::Stop::kNone && tg.sync(kColour, kW * kH * 4, false);
      continue;
    }
    if (s.kind == kRewrite) {
      quad(0, -1.0f + 4.25f / 120.0f, -1.0f + 12.25f / 120.0f, -1.0f + 28.25f / 160.0f,
           -1.0f + 36.25f / 160.0f);
      p.written(0x18010200, 0x100);
      continue;
    }
    put(g, 0x203, 0x200 + 0x100 * s.kind);
    put(g, 0x101, s.blend != 0 ? s.blend : blend);
    put(g, 0x107, s.mask != 0 ? s.mask : depth);
    if (constant) {
      const float* q = kPalette[s.kind];
      put(g, 0x0FB, uint32_t(q[0] * 255) | uint32_t(q[1] * 255) << 8 | uint32_t(q[2] * 255) << 16 |
                        uint32_t(q[3] * 255) << 24);
    }
    uniform(g, 20, s.dx, s.dy, s.dz, 0);
    put(g, 0x25F, 1);
    put(g, 0x22F, 1);
    r.ok = g.status().stop == pica::Stop::kNone;
  }
  r.ok = r.ok && p.draw_held();
  r.joined = p.instanced_draws(), r.calls = p.instanced_calls();
  r.px = static_cast<uint8_t*>(malloc(size_t(kW) * kH * 4));
  glReadPixels(0, 0, GLsizei(kW), GLsizei(kH), GL_RGBA, GL_UNSIGNED_BYTE, r.px);
  r.ok = r.ok && glGetError() == GL_NO_ERROR;
  pipeline::levers = 0;
  return r;
}

// The cell (i % 20, i / 20) of 12 pixels: c20's x and y.
float cx(uint32_t i) { return float(i % 20) * 24.0f / 240.0f; }
float cy(uint32_t i) { return float(i / 20) * 24.0f / 320.0f; }

struct Compared {
  uint32_t diff, lit;  // pixels that differ; pixels of `one` that are not black
  uint64_t joined, calls;
  bool ok;
};
Compared compare(const char* name, const Step* steps, uint32_t n, uint32_t depth = kLess,
                 uint32_t blend = kOpaque, uint32_t alpha_test = 0, bool constant = false) {
  const Result one = run(false, steps, n, depth, blend, alpha_test, constant);
  const Result held = run(true, steps, n, depth, blend, alpha_test, constant);
  Compared c = {0, 0, held.joined, held.calls, one.ok && held.ok && one.joined == 0};
  for (uint32_t i = 0; i < kW * kH; ++i) {
    if (memcmp(one.px + 4 * i, held.px + 4 * i, 4) != 0) ++c.diff;
    if ((one.px[4 * i] | one.px[4 * i + 1] | one.px[4 * i + 2]) != 0) ++c.lit;
  }
  printf("%s: %llu joined in %llu calls, %u pixels differ, %u lit\n", name,
         (unsigned long long)c.joined, (unsigned long long)c.calls, c.diff, c.lit);
  free(one.px);
  free(held.px);
  return c;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  const uint32_t slots = vshader::instance_slots();
  CHECK(slots >= 2);

  // 1. 300 kinds' pairs in turn (6 kinds, each drawn twice in its own cell, the second nearer):
  // 300 holes in one list, each an instanced call of 2 - beyond kPoolMax (256), so the list runs
  // in the middle of a draw, and beyond the uniform ring (4 MiB, one instanced call's range a
  // block), which wraps inside the run. The picture the same as each draw drawn when it comes.
  {
    static Step steps[600];
    for (uint32_t i = 0; i < 300; ++i) {
      steps[2 * i] = {i % kKinds, cx(i), cy(i), 0};
      steps[2 * i + 1] = {i % kKinds, cx(i), cy(i), 0.01f};
    }
    const Compared c = compare("300 pairs, 300 holes", steps, 600);
    CHECK(c.ok && c.lit == 300 * 64 && c.diff == 0);
    CHECK(c.joined == 300 && c.calls == 300);
  }

  // 2. 4 holes of kinds 2-5 (cells 3-6), A (hole 4, cell 1), then B (cell 0, nearer each) so
  // often that its full holes reach kPoolMax while A's slot stays open (A not full: parked and
  // opened again by each new B): B's 252nd hole is listed after the run at kPoolMax, as hole 0
  // of the new list. Then A once more, in cell 2. The run made A's hole: the last A must be
  // drawn (a hole of its own), not added to a hole that has run already. (A at hole 4 keeps its
  // record: the new list's first hole reuses record 0.)
  {
    const uint32_t before = 4, nb = (256 - before - 1) * slots + 1, n = before + 1 + nb + 1;
    Step* steps = static_cast<Step*>(calloc(n, sizeof(Step)));
    CHECK(steps != nullptr);
    for (uint32_t i = 0; i < before; ++i) steps[i] = {2 + i, cx(3 + i), cy(3 + i), 0};
    steps[before] = {0, cx(1), cy(1), 0};
    for (uint32_t i = 0; i < nb; ++i) steps[before + 1 + i] = {1, 0, 0, 0.4f * float(i) / float(nb)};
    steps[n - 1] = {0, cx(2), cy(2), 0};
    const Compared c = compare("kinds, A, B up to kPoolMax holes, A", steps, n);
    CHECK(c.ok && c.lit == (before + 3) * 64 && c.diff == 0);
    free(steps);
  }

  // 3. A in cell 1, B in cell 0 nearer with only RGB written, A again in cell 0. In order B keeps
  // cell 0's RGB and the clear's alpha (A fails Less behind it); A's repeat drawn before B would
  // leave A's alpha under B's RGB - all 64 pixels. B must close A's slot.
  {
    const Step s[3] = {{0, cx(1), cy(1), 0},
                       {1, 0, 0, 0.1f, 0, 1u | 4u << 4 | 0x7u << 8 | 1u << 12},
                       {0, 0, 0, 0}};
    const Compared c = compare("A, B RGB only nearer, A", s, 3);
    CHECK(c.ok && c.joined == 0 && c.diff == 0 && c.lit == 128);
  }

  // 4. A in cell 1, B in cell 0 farther with the depth test off (as Always, depth written), A
  // again in cell 0. In order A's repeat is nearer than B and shows; drawn before B it is
  // overwritten - all 64 pixels. B must close A's slot.
  {
    const Step s[3] = {{0, cx(1), cy(1), 0},
                       {1, 0, 0, -0.1f, 0, 4u << 4 | 0xFu << 8 | 1u << 12},
                       {0, 0, 0, 0}};
    const Compared c = compare("A, B depth test off farther, A", s, 3);
    CHECK(c.ok && c.joined == 0 && c.diff == 0 && c.lit == 128);
  }

  CHECK(glGetError() == GL_NO_ERROR);
  return pass("slots_edges");
}
