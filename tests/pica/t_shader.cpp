// The vertex shader on the CPU (runtime/pica/vsh.h): the configuration vsh_config()
// decodes and every register it stops at; the reference interpreter vsh_run() on a program we
// wrote, each result worked out by hand from 3dbrew GPU/Shader Instruction Set
// (https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set); and the instructions that stop,
// with the same line from vsh_run() and vsh_glsl().
#include <math.h>
#include <stdlib.h>

#include "vsh_test.h"

using namespace vt;

namespace {

// Program A: every arithmetic opcode, swizzles, negations, masks, the address register.
// c0 = (1, 2, 3, 4), c1 = (0.5, -1, 2, 8), c2 = (10, 20, 30, 40), c3 = (16, 0.25, 0, 0),
// c4 = (2.7, -1.5, 0, 0), c5 = (200, 0, 0, 0), c6 = (0, 40, 0, 0); v0 = (1, 2, 3, 4),
// v1 = (2, 0.5, -1, 4).
const uint32_t kDescA[] = {
    desc(kAll),                                                  // 0
    desc(kAll, sel(3, 2, 1, 0)),                                 // 1 SRC1 .wzyx
    desc(kX | kZ, kXyzw, true),                                  // 2 -SRC1, .xz
    desc(kAll, kXyzw, false, sel(1, 0, 3, 2)),                   // 3 SRC2 .yxwz
    desc(kAll, sel(3, 3, 3, 3)),                                 // 4 SRC1 .wwww
    desc(kX | kY),                                               // 5 .xy
    desc(kAll, kXyzw, true, kXyzw, false, kXyzw, true),          // 6 -SRC1, -SRC3
    desc(kAll, sel(3, 2, 1, 0), true),                           // 7 -SRC1.wzyx
    desc(kX),                                                    // 8 .x
    desc(kY),                                                    // 9 .y
};
const uint32_t kCodeA[] = {
    f1(kMov, r(0), v(0), 0, 0),        // 0  r0 = (1, 2, 3, 4)
    f1(kAdd, r(1), c(0), r(0), 1),     // 1  r1 = c0.wzyx + r0 = (5, 5, 5, 5)
    f1(kMul, o(0), c(1), v(1), 2),     // 2  o0.xz = (-c1 * v1).xz: (-1, _, 2, _)
    f1(kDp3, o(12), c(0), v(0), 0),    // 3  o12 = 1 + 4 + 9 = 14
    f1(kDp4, o(1), c(2), v(1), 0),     // 4  o1 = 20 + 10 - 30 + 160 = 160
    f1(kMax, o(2), c(1), v(1), 3),     // 5  o2 = max(c1, v1.yxwz) = (0.5, 2, 4, 8)
    f1(kRcp, o(13), c(1), 0, 4),       // 6  o13 = 1 / c1.w = 0.125
    f1(kRsq, o(14), c(3), 0, 5),       // 7  o14.xy = 1 / sqrt(16) = 0.25
    mad(o(3), v(1), c(2), r(0), 0),    // 8  o3 = v1 * c2 + r0 = (21, 12, -27, 164)
    f1(kMova, 0, c(4), 0, 5),          // 9  a0 = (2, -1), truncated
    f1(kMov, o(4), c(0), 0, 0, 1),     // 10 o4 = c[0 + a0.x] = c2
    f1(kMov, o(5), c(1), 0, 0, 2),     // 11 o5 = c[1 + a0.y] = c0
    f1(kMov, o(15), c(0), 0, 0, 2),    // 12 o15 = c[(0 - 1) & 0x7F = 127 > 95] = (1, 1, 1, 1)
    f1(kMova, 0, c(5), 0, 8),          // 13 a0.x = 200, a0.y stays -1
    f1(kMov, o(6), c(3), 0, 0, 1),     // 14 o6 = c3: 200 is out of byte bounds, not applied
    f1(kMova, 0, c(6), 0, 9),          // 15 a0.y = 40
    f1(kMov, o(7), c(90), 0, 0, 2),    // 16 o7 = c[130 & 0x7F = 2] = c2
    f1(kMov, o(8), c(60), 0, 0, 2),    // 17 o8 = c[100 > 95] = (1, 1, 1, 1)
    f1(kMov, o(9), r(1), 0, 0, 1),     // 18 o9 = r1: no address register on a temporary
    kNop,                              // 19
    f1(kMov, o(10), v(0), 0, 7),       // 20 o10 = -v0.wzyx = (-4, -3, -2, -1)
    mad(o(11), v(0), c(0), r(1), 6),   // 21 o11 = -v0 * c0 - r1 = (-6, -9, -14, -21)
    kEnd,                              // 22
    f1(kMov, o(12), v(1), 0, 0),       // 23 after the END: not run
};
const float kIn[16][4] = {{1, 2, 3, 4}, {2, 0.5f, -1, 4}};
const float kWantA[16][4] = {
    {-1, 0, 2, 0},     {160, 160, 160, 160}, {0.5f, 2, 4, 8},       {21, 12, -27, 164},
    {10, 20, 30, 40},  {1, 2, 3, 4},         {16, 0.25f, 0, 0},     {10, 20, 30, 40},
    {1, 1, 1, 1},      {5, 5, 5, 5},         {-4, -3, -2, -1},      {-6, -9, -14, -21},
    {14, 14, 14, 14},  {0.125f, 0.125f, 0.125f, 0.125f}, {0.25f, 0.25f, 0, 0}, {1, 1, 1, 1}};

void program_a(pica::Gpu& g) {
  load(g, kCodeA, sizeof kCodeA / 4, kDescA, sizeof kDescA / 4);
  uniform(g, 0, 1, 2, 3, 4);
  uniform(g, 1, 0.5f, -1, 2, 8);
  uniform(g, 2, 10, 20, 30, 40);
  uniform(g, 3, 16, 0.25f, 0, 0);
  uniform(g, 4, 2.7f, -1.5f, 0, 0);
  uniform(g, 5, 200, 0, 0, 0);
  uniform(g, 6, 0, 40, 0, 0);
  uniform(g, 60, 7, 7, 7, 7);
  uniform(g, 90, 9, 9, 9, 9);
  config(g, 0, 0, 7, kMap);
}

// The stop of a one-instruction-then-END program whose first word is `word`, from both.
void stop_of(uint32_t word, const char* want) {
  pica::Gpu g;
  const uint32_t code[] = {f1(kMov, r(0), v(0), 0, 0), word, kEnd};
  const uint32_t d[] = {desc(kAll)};
  load(g, code, 3, d, 1);
  config(g, 0, 0, 7, kMap);
  pica::VshConfig v;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
  float out[16][4];
  char* src = nullptr;
  uint32_t inputs;
  const uint32_t a = pica::vsh_run(g, v, kIn, out), b = pica::vsh_glsl(g, v, &src, &inputs);
  CHECK(a == b && src == nullptr && vsh_line_is(a, want));
}

}  // namespace

int main() {
  // The configuration.
  pica::Gpu g;
  program_a(g);
  const uint32_t f24[] = {7, hdr(0x2C0, 0xF, 3, true), 0x40800040, 0x00003F00, 0x00000000, 0};
  CHECK(g.submit(f24, 6).stop == pica::Stop::kNone);
  put(g, 0x2BA, 0x7FFF0003);
  put(g, 0x2B0, 0x7FFF8001);
  pica::VshConfig v;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
  CHECK(v.entry == 3 && v.bools == 0x8001 && v.outputs == 7);
  for (uint32_t k = 0; k < 7; ++k) CHECK(v.out_reg[k] == k);
  CHECK(v.position[0] == 0 && v.position[1] == 1 && v.position[2] == 2 && v.position[3] == 3);
  CHECK(v.c[1][0] == 0.5f && v.c[1][1] == -1 && v.c[1][3] == 8 && v.c[4][0] == 2.7f);
  CHECK(v.c[7][0] == 0 && v.c[7][1] == 1 && v.c[7][2] == 2 && v.c[7][3] == 3);  // float24
  // the uniforms are decoded when written (Gpu::vsh_floats), so each write after a
  // draw's vsh_config() shows in the next one: c1 again as float32, c4 (a float32 one) now as
  // float24, the others as they were.
  {
    pica::Gpu u;
    program_a(u);
    CHECK(pica::vsh_config(u, &v) == pica::kNumRegs && v.c[1][0] == 0.5f && v.c[4][0] == 2.7f);
    uniform(u, 1, 3, 4, 5, 6);
    const uint32_t c4[] = {4, hdr(0x2C0, 0xF, 3, true), 0x40800040, 0x00003F00, 0x00000000, 0};
    CHECK(u.submit(c4, 6).stop == pica::Stop::kNone);
    CHECK(pica::vsh_config(u, &v) == pica::kNumRegs);
  }
  CHECK(v.c[1][0] == 3 && v.c[1][1] == 4 && v.c[1][2] == 5 && v.c[1][3] == 6);
  CHECK(v.c[4][0] == 0 && v.c[4][1] == 1 && v.c[4][2] == 2 && v.c[4][3] == 3);
  CHECK(v.c[2][3] == 40 && v.c[5][0] == 200 && v.c[60][1] == 7 && v.c[90][2] == 9);
  // Output k is the k-th enabled register; the position anywhere in the map.
  pica::Gpu m;
  const uint32_t map[3] = {0x0B0A0908, 0x1F1F1F1F, 0x02030001};
  config(m, 0, 0, 3, map);
  put(m, 0x2BD, 0x51);  // o0, o4, o6
  CHECK(pica::vsh_config(m, &v) == pica::kNumRegs);
  CHECK(v.out_reg[0] == 0 && v.out_reg[1] == 4 && v.out_reg[2] == 6);
  CHECK(v.position[0] == 9 && v.position[1] == 8 && v.position[2] == 11 && v.position[3] == 10);
  // The quaternion and the view vector where the map puts them (a map: o5 the
  // quaternion x-w, o6 the view x-z), here scattered over two outputs.
  {
    pica::Gpu q;
    const uint32_t qmap[3] = {0x03020100, 0x05120713, 0x04061F14};
    config(q, 0, 0, 3, qmap);
    put(q, 0x2BD, 0x7);
    CHECK(pica::vsh_config(q, &v) == pica::kNumRegs && v.semantics == 0x1C00FF);
    CHECK(v.normquat[0] == 11 && v.normquat[1] == 7 && v.normquat[2] == 10 && v.normquat[3] == 5);
    CHECK(v.view[0] == 6 && v.view[1] == 4 && v.view[2] == 8);
  }
  // What stops: the register named.
  struct Case {
    uint32_t id, value, stop;
  };
  const Case stops[] = {
      {0x2BA, 0x00000000, 0x2BA}, {0x2BA, 0x7FFF0200, 0x2BA}, {0x2B0, 0x00000001, 0x2B0},
      {0x04F, 0, 0x04F},          {0x04F, 8, 0x04F},          {0x2BD, 0x3F, 0x2BD},
      {0x2BD, 0xFF, 0x2BD},       {0x051, 0x0B0A0928, 0x051}, {0x052, 0x1F11, 0x052},
      {0x052, 0x1F15, 0x052},     {0x052, 0x1F18, 0x052},     {0x053, 0x1F1F1F08, 0x053},
      {0x050, 0x1F020100, 0x050},
  };
  for (const Case& s : stops) {
    pica::Gpu k;
    config(k, 0, 0, 7, kMap);
    put(k, s.id, s.value);
    CHECK(pica::vsh_config(k, &v) == s.stop);
  }

  // MIN with a negated and swizzled source: -c1.wzyx = (-8, -2, 1, -0.5), v0 = (1, 2, 3, 4),
  // so MIN(-c1.wzyx, v0) = (-8, -2, 1, -0.5), and the same on GLSL (g_vsh_ops).
  {
    pica::Gpu n;
    const uint32_t code[] = {f1(kMin, o(0), vt::c(1), vt::v(0), 0), kEnd};
    const uint32_t d[] = {desc(kAll, sel(3, 2, 1, 0), true)};
    load(n, code, 2, d, 1);
    uniform(n, 1, 0.5f, -1, 2, 8);
    config(n, 0, 0, 7, kMap);
    pica::VshConfig m;
    CHECK(pica::vsh_config(n, &m) == pica::kNumRegs);
    float got[16][4];
    CHECK(pica::vsh_run(n, m, kIn, got) == pica::kNumRegs);
    CHECK(got[0][0] == -8 && got[0][1] == -2 && got[0][2] == 1 && got[0][3] == -0.5f);
    char* src = nullptr;
    uint32_t inputs = 0;
    CHECK(pica::vsh_glsl(n, m, &src, &inputs) == pica::kNumRegs && src != nullptr);
    CHECK(strstr(src, "vmin(") != nullptr);
    free(src);
  }
  // The integer uniform registers i0-i3: X, Y, Z, W in bits 0-7 ... 24-31.
  {
    pica::Gpu n;
    int_uniform(n, 0, 2, 1, 2, 0);
    int_uniform(n, 3, 0xA1, 0xB2, 0xC3, 0xD4);
    load(n, kCodeA, 1, kDescA, 1);
    config(n, 0, 0, 7, kMap);
    pica::VshConfig m;
    CHECK(pica::vsh_config(n, &m) == pica::kNumRegs);
    CHECK(m.ints[0][0] == 2 && m.ints[0][1] == 1 && m.ints[0][2] == 2 && m.ints[0][3] == 0);
    CHECK(m.ints[3][0] == 0xA1 && m.ints[3][1] == 0xB2 && m.ints[3][2] == 0xC3 &&
          m.ints[3][3] == 0xD4);
  }

  // Program A on the interpreter, from entry point 0.
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
  v.entry = 0;
  float out[16][4];
  CHECK(pica::vsh_run(g, v, kIn, out) == pica::kNumRegs);
  for (uint32_t i = 0; i < 16; ++i)
    for (uint32_t c = 0; c < 4; ++c) {
      if (fabsf(out[i][c] - kWantA[i][c]) > 1e-6f) printf("o%u.%u = %g\n", i, c, out[i][c]);
      CHECK(fabsf(out[i][c] - kWantA[i][c]) <= 1e-6f);
    }
  // From entry point 3: r0 and r1 were never written and read as 0.
  v.entry = 3;
  CHECK(pica::vsh_run(g, v, kIn, out) == pica::kNumRegs);
  CHECK(out[3][0] == 20 && out[3][3] == 160 && out[9][0] == 0 && out[0][0] == 0);
  // The translation reads v0 and v1 and writes seven outputs.
  char* src = nullptr;
  uint32_t inputs = 0;
  v.entry = 0;
  CHECK(pica::vsh_glsl(g, v, &src, &inputs) == pica::kNumRegs && src != nullptr);
  CHECK(inputs == 3 && strstr(src, "layout(location = 1) in vec4 v1;") != nullptr);
  CHECK(strstr(src, "out vec4 pica_o6;") && !strstr(src, "pica_o7"));
  CHECK(strstr(src, "crel(0, a0.x)") && strstr(src, "crel(90, a0.y)"));
  free(src);

  // What stops, naming the instruction's opcode and word; vsh_run and vsh_glsl agree.
  stop_of(0x03u << 26, "pica: STOP vertex shader DPH (0x03) at word 1 frame 0");
  stop_of(0x10u << 26, "pica: STOP vertex shader 0x10 at word 1 frame 0");
  stop_of(0x33u << 26, "pica: STOP vertex shader MADI (0x33) at word 1 frame 0");
  stop_of(0x29u << 26, "pica: STOP vertex shader LOOP (0x29) at word 1 frame 0");
  stop_of(0x20u << 26, "pica: STOP vertex shader BREAK (0x20) at word 1 frame 0");
  // aL names a constant: stops; on a temporary it is ignored, as a0.
  stop_of(f1(kMov, o(1), c(3), 0, 0, 3), "pica: STOP vertex shader MOV (0x13) at word 1 frame 0");
  pica::Gpu l;
  const uint32_t al[] = {f1(kMov, o(1), r(3), 0, 0, 3), kEnd};
  const uint32_t d0 = desc(kAll);
  load(l, al, 2, &d0, 1);
  config(l, 0, 0, 7, kMap);
  CHECK(pica::vsh_config(l, &v) == pica::kNumRegs);
  CHECK(pica::vsh_run(l, v, kIn, out) == pica::kNumRegs);
  // A program without an END runs past the last code word (here all of it is ADD with an empty
  // mask, as memory nothing was written to).
  pica::Gpu z;
  config(z, 0, 0, 7, kMap);
  CHECK(pica::vsh_config(z, &v) == pica::kNumRegs);
  const uint32_t none = pica::vsh_run(z, v, kIn, out);
  CHECK(none == pica::vsh_glsl(z, v, &src, &inputs) && src == nullptr);
  CHECK(vsh_line_is(none, "pica: STOP vertex shader without END frame 0"));
  CHECK(vsh_line_is(pica::vsh_stop(511, 0x2B),
                    "pica: STOP vertex shader SETEMIT (0x2B) at word 511 frame 0"));
  return pass("shader");
}
