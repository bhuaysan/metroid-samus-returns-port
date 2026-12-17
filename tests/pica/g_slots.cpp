// The renderer's slots (runtime/pica/replay/pipeline.h, the default; kLeverSingle set is the
// single held draw): several held draws at once, a repeat joining the held draw of its kind
// across draws of other kinds, so its instances are drawn at that draw's place - before the draws
// in between. Each case draws one sequence through a Pipeline that draws every draw when it comes
// and through one with the slots (and the deferral; both the default), and compares the colour
// buffers pixel for pixel:
// - kinds A B A B ... (two vertex arrays, red and green, the same registers otherwise), opaque,
//   depth Less with write: the repeats join across the other kind (instanced calls, fewer
//   calls than kinds' draws), the picture the same; also where they overlap at other depths;
// - the same overlapping at equal depth (a tie): under Less the first drawn wins, and the reorder
//   changes that pixel - the tie limit pipeline.h's Slots note names, pinned here;
// - the guard: under LessEqual, with a blend, with the alpha test, without depth write, the
//   kinds do not commute and nothing joins across a draw of another kind; the picture the same;
// - a flush point between (a read of the colour buffer's memory, Targets::sync) and vertices
//   written anew in memory between (Pipeline::written): no repeat joins a draw from before;
// - more repeats than one instanced call holds, and more kinds than open slots (kSlots);
// - a single draw after an instanced call: drawn with its own program, not the variant;
// - a kind that does not commute between two of another: it closes their slot;
// - kinds that differ in a fragment uniform (the combiner's constant): each instanced call draws
//   with the values its held draw had;
// - kinds that read different texture units (A unit 0, B unit 1): each variant is made with its
//   held draw's own texture text, so the repeats join;
// - kinds that read the same unit at other places of the vertex shader's outputs (B's texcoord0
//   u and v swapped): each variant samples at its held draw's coordinates, not the other kind's.
#include <GLES3/gl32.h>
#include <stdlib.h>
#include <string.h>

#include "egl.h"
#include "pipeline.h"
#include "texture.h"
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

// With it, kind k's stage 0 replaces with texture unit k % 2 (an 8x8 RGBA8 of its own colour),
// at texture coordinates o2 (unit 0) and o3 (unit 1), both v1.
bool g_textured = false;
// With it (and g_textured), both kinds read unit 0, whose texels' first half (Morton order) is
// 0x80 and second half 0xC0, clamped to the edge, and the texel is the colour (stages 1-5 pass
// it on; without, the palette's colour is, and the texture text only has to compile); kind 1's output map swaps texcoord0's u and v
// in o2 (0x1F100C0D), so kind 0 (o2 = (1, 0)) samples one corner and its variant made with kind
// 1's text the other.
bool g_swapped = false;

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
  if (g_textured) {
    const uint32_t code[] = {f1(kAdd, o(0), c(20), v(0), 0), f1(kMov, o(1), v(1), 0, 0),
                             f1(kMov, o(2), v(1), 0, 0), f1(kMov, o(3), v(1), 0, 0), kEnd};
    const uint32_t d = desc(kAll);
    load(g, code, 5, &d, 1);
    config(g, 0, 0, 4, kMap);  // o2 texcoord0 u, v; o3 texcoord1 u, v
    for (uint32_t n = 0; n < 2; ++n) {
      memset(vram + (0x18200000 + 0x1000 * n - pica::kVramPhysical), n == 0 ? 0x80 : 0xC0, 256);
      const uint32_t b = n == 0 ? 0x081 : 0x091;  // BORDER_COLOR: DIM, PARAM, LOD, ADDR1 after it
      put(g, b + 1, 8u << 16 | 8);
      put(g, b + 2, 0);
      put(g, b + 3, 0);
      put(g, b + 4, (0x18200000 + 0x1000 * n) >> 3);
      put(g, n == 0 ? 0x08E : 0x096, pica::kTexRGBA8);
    }
    if (g_swapped) {
      memset(vram + (0x18200000 - pica::kVramPhysical), 0x80, 128);
      memset(vram + (0x18200000 + 128 - pica::kVramPhysical), 0xC0, 128);
      // TEXENV1-5 sources: Previous (RGB and alpha), so that stage 0's texel is the colour.
      const uint32_t later[] = {0x0C8, 0x0D0, 0x0D8, 0x0F0, 0x0F8};
      for (uint32_t r : later) put(g, r, 0x000F000F);
    }
    put(g, 0x080, 0x00011003);  // units 0 and 1 on
    put(g, 0x064, 1);
  }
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
    if (g_textured) put(g, 0x0C0, s.kind % 2 == 0 || g_swapped ? 0x00030003 : 0x00040004);
    if (g_swapped) put(g, 0x052, s.kind % 2 == 0 ? kMap[2] : 0x1F100C0Du);  // o2: u v / v u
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
  static Step steps[400];

  // 1. A B A B ... 10 of each, each in a cell of its own: A's 9 repeats and B's join their held
  // draw across the other kind - 2 instanced calls, 18 joined; the picture the same.
  {
    for (uint32_t i = 0; i < 20; ++i) steps[i] = {i % 2, cx(i), cy(i), 0};
    const Compared c = compare("A B x10, cells", steps, 20);
    CHECK(c.ok && c.lit == 20 * 64 && c.diff == 0);
    CHECK(c.joined == 18 && c.calls == 2);
  }

  // 2. A B A B ... overlapping in one cell at different depths (each draw nearer than the one
  // before): the nearest, the last B, wins either way.
  {
    for (uint32_t i = 0; i < 8; ++i) steps[i] = {i % 2, 0, 0, 0.04f * float(i)};
    const Compared c = compare("A B x4, one cell, nearer each", steps, 8);
    CHECK(c.ok && c.lit == 64 && c.diff == 0 && c.joined == 6);
  }

  // 3. A tie: A in cell 1, B in cell 0, A again in cell 0 at B's depth. Drawn in order B keeps
  // cell 0 (Less: the second fails); with the slots A's repeat is drawn at A's place, before B,
  // and keeps it - the 64 pixels of cell 0 differ: the tie limit pipeline.h's Slots note names,
  // pinned here so that a guard is seen.
  {
    const Step tie[3] = {{0, cx(1), cy(1), 0}, {1, 0, 0, 0}, {0, 0, 0, 0}};
    const Compared c = compare("tie under Less", tie, 3);
    CHECK(c.ok && c.joined == 1 && c.diff == 64);
  }

  // 4. The guard: the same tie under LessEqual, with blend Subtract (One, One), with the alpha
  // test on (Greater than 0, which every fragment passes), without depth write - nothing joins
  // across B, the picture the same (each but the alpha test's would differ reordered).
  {
    const Step tie[3] = {{0, cx(1), cy(1), 0}, {1, 0, 0, 0}, {0, 0, 0, 0}};
    const struct {
      const char* name;
      uint32_t depth, blend, alpha;
    } guard[4] = {{"tie under LessEqual", kLessEqual, kOpaque, 0},
                  {"tie with blend Subtract", kLess, kBlendSub, 0},
                  {"tie with the alpha test", kLess, kOpaque, 1u | 6u << 4},
                  {"tie without depth write", depth_mask(4, false), kOpaque, 0}};
    for (const auto& k : guard) {
      const Compared c = compare(k.name, tie, 3, k.depth, k.blend, k.alpha);
      CHECK(c.ok && c.joined == 0 && c.diff == 0 && c.lit != 0);
    }
  }

  // 5. A flush point between: A B, a read of the buffer's memory, A B. The read draws what is
  // held; the A and B after it are held anew (no join across it).
  {
    const Step flush[5] = {{0, cx(0), cy(0), 0}, {1, cx(1), cy(1), 0}, {kRead, 0, 0, 0},
                           {0, cx(2), cy(2), 0}, {1, cx(3), cy(3), 0}};
    const Compared c = compare("A B, read, A B", flush, 5);
    CHECK(c.ok && c.joined == 0 && c.diff == 0 && c.lit == 4 * 64);
  }

  // 6. Vertices written anew between: A B, A's vertices one cell up, A B. The A after the write
  // must draw the new vertices; joined to the A before, it would draw the old ones.
  {
    const Step write[5] = {{0, cx(0), cy(0), 0}, {1, cx(1), cy(1), 0}, {kRewrite, 0, 0, 0},
                           {0, cx(2), cy(2), 0}, {1, cx(3), cy(3), 0}};
    const Compared c = compare("A B, A rewritten, A B", write, 5);
    CHECK(c.ok && c.joined == 0 && c.diff == 0 && c.lit == 4 * 64);
  }

  // 7. More repeats than one call holds: A B A B ..., slots + 8 of each, each in its own cell:
  // each kind's held draw goes out full and its next repeat is held anew - 4 calls.
  {
    const uint32_t n = 2 * (slots + 8);
    CHECK(n <= 400);
    for (uint32_t i = 0; i < n; ++i) steps[i] = {i % 2, cx(i), cy(i), 0};
    const Compared c = compare("A B beyond one call", steps, n);
    CHECK(c.ok && c.lit == n * 64 && c.diff == 0);
    CHECK(c.calls == 4 && c.joined == n - 4);
  }

  // 8. More kinds than open slots: kinds 0-5 in turn, 3 rounds (kSlots 4 < 6): a kind's slot is
  // closed by the time it comes again, so each draw is held anew; the picture the same.
  {
    static_assert(pipeline::Pipeline::kSlots < kKinds);
    for (uint32_t i = 0; i < 3 * kKinds; ++i) steps[i] = {i % kKinds, cx(i), cy(i), 0};
    const Compared c = compare("6 kinds in turn", steps, 3 * kKinds);
    CHECK(c.ok && c.lit == 3 * kKinds * 64 && c.diff == 0 && c.joined == 0);
  }

  // 9. Kinds 0-3 in turn (as many as slots), 3 rounds: every repeat joins.
  {
    for (uint32_t i = 0; i < 12; ++i) steps[i] = {i % 4, cx(i), cy(i), 0};
    const Compared c = compare("4 kinds in turn", steps, 12);
    CHECK(c.ok && c.lit == 12 * 64 && c.diff == 0 && c.joined == 8 && c.calls == 4);
  }

  // 10. A B A B, then C once: C's call (one draw, the program's own c) comes after B's instanced
  // call, which puts the variant in use; the hole puts the held draw's program back.
  {
    const Step tail[5] = {{0, cx(0), cy(0), 0}, {1, cx(1), cy(1), 0}, {0, cx(2), cy(2), 0},
                          {1, cx(3), cy(3), 0}, {2, cx(4), cy(4), 0}};
    const Compared c = compare("A B A B C", tail, 5);
    CHECK(c.ok && c.lit == 5 * 64 && c.diff == 0 && c.joined == 2 && c.calls == 2);
  }
  // 11. A, B with blend Subtract (a kind that does not commute), A again over B at its depth:
  // B closes A's slot, A's repeat is held anew after B (B wins the tie in order).
  {
    const Step mixed[3] = {{0, cx(1), cy(1), 0, 0}, {1, 0, 0, 0, kBlendSub}, {0, 0, 0, 0, 0}};
    const Compared c = compare("A, B subtract, A", mixed, 3);
    CHECK(c.ok && c.joined == 0 && c.diff == 0 && c.lit == 128);
  }

  // 12. A B A B with the colour from the combiner's constant, a uniform of the one program: A's
  // instances get A's constant (the values held with A), not B's (the program's last).
  {
    for (uint32_t i = 0; i < 8; ++i) steps[i] = {i % 2, cx(i), cy(i), 0, 0};
    const Compared c = compare("A B x4, constant colours", steps, 8, kLess, kOpaque, 0, true);
    CHECK(c.ok && c.lit == 8 * 64 && c.diff == 0 && c.joined == 6 && c.calls == 2);
  }

  // 13. A B A B with A reading texture unit 0 and B unit 1: each repeat joins its kind's held
  // draw, its variant made with that draw's texture text - the last draw set up is the other
  // kind's, whose text declares only the other unit (a variant made with it did not compile, and
  // nothing joined).
  {
    g_textured = true;
    for (uint32_t i = 0; i < 4; ++i) steps[i] = {i % 2, cx(i), cy(i), 0, 0};
    const Compared c = compare("A B x2, texture units 0 and 1", steps, 4);
    g_textured = false;
    CHECK(c.ok && c.lit == 4 * 64 && c.diff == 0 && c.joined == 2 && c.calls == 2);
  }

  // 14. A B A B, both reading texture unit 0, B with texcoord0's u and v swapped in o2: A's
  // variant is made after B was set up (B's text: unit 0 at o2.y, o2.x), so made with it, A's
  // repeat would sample the other corner - the pictures differ, though it compiles and joins.
  {
    g_textured = g_swapped = true;
    for (uint32_t i = 0; i < 4; ++i) steps[i] = {i % 2, cx(i), cy(i), 0, 0};
    const Compared c = compare("A B x2, unit 0, B's coordinates swapped", steps, 4);
    g_textured = g_swapped = false;
    CHECK(c.ok && c.lit == 4 * 64 && c.diff == 0 && c.joined == 2 && c.calls == 2);
  }

  CHECK(glGetError() == GL_NO_ERROR);
  return pass("slots");
}
