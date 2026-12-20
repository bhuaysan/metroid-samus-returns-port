// The vertex shader's flow control on the CPU (runtime/pica/vsh.h): CMP, IFU, IFC, CALL,
// CALLU, CALLC and LOOP in the reference interpreter vsh_run(), each result worked out by hand
// from 3dbrew GPU/Shader Instruction Set ("Comparison operator", "Conditions", "Control Flow",
// saved at https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set) and the integer uniform
// registers from 3dbrew GPU/Internal Registers (GPUREG_SH_INTUNIFORM_Ii, saved at
// https://www.3dbrew.org/wiki/GPU/Internal_Registers); the programs whose flow the GLSL
// translation cannot express, where vsh_glsl() stops and the interpreter does what the page's
// stacks do; and what stops both.
#include "vsh_test.h"

using namespace vt;

namespace {

const uint32_t kD[] = {desc(kAll)};

// Program B. c0 = (1, 2, 3, 4), c1 = (10, 10, 10, 10), c2 = (20, ...), c3 = (30, ...).
//   0  CMP c0, v0: cmp.x = c0.x < v0.x (LT), cmp.y = c0.y >= v0.y (GE)
//   1  IFC AND, REFX 1, REFY 1: body [2, 5), else [5, 7)
//   2    CALL [12, 16)
//   3    MOV o0, c1
//   4    NOP
//   5    MOV o0, c2
//   6    NOP
//   7  IFU b3: body [8, 10), else [10, 11)
//   8    ADD o3, c1, v0
//   9    NOP
//   10   MOV o3, c3
//   11 END
//   12 MOV r0, v0                 the function
//   13 IFC X, REFX 1: body [14, 15), no else
//   14   MOV o2, c3
//   15 MOV o1, r0
const uint32_t kCodeB[] = {
    cmp(2, 5, c(0), v(0), 0), ifc(1, 1, 1, 5, 2),   call(12, 4),
    f1(kMov, o(0), c(1), 0, 0), kNop,               f1(kMov, o(0), c(2), 0, 0),
    kNop,                       ifu(3, 10, 1),      f1(kAdd, o(3), c(1), v(0), 0),
    kNop,                       f1(kMov, o(3), c(3), 0, 0), kEnd,
    f1(kMov, r(0), v(0), 0, 0), ifc(2, 1, 0, 15, 0), f1(kMov, o(2), c(3), 0, 0),
    f1(kMov, o(1), r(0), 0, 0)};

void uniforms(pica::Gpu& g) {
  uniform(g, 0, 1, 2, 3, 4);
  uniform(g, 1, 10, 10, 10, 10);
  uniform(g, 2, 20, 20, 20, 20);
  uniform(g, 3, 30, 30, 30, 30);
}

bool vec_is(const float* v, float x, float y, float z, float w) {
  return v[0] == x && v[1] == y && v[2] == z && v[3] == w;
}

// `code` loaded with descriptor 0 = .xyzw, uniforms as program B's, bools `bools`; vsh_run on
// v0 = `v0` into `out`, and vsh_glsl's result (its source freed).
struct Run {
  uint32_t run, glsl;
  float out[16][4];
};
Run run(const uint32_t* code, uint32_t n, uint32_t bools, const float v0[4]) {
  pica::Gpu g;
  load(g, code, n, kD, 1);
  uniforms(g);
  config(g, 0, bools, 7, kMap);
  pica::VshConfig v;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
  float in[16][4] = {};
  memcpy(in[0], v0, 16);
  Run r;
  memset(&r, 0, sizeof r);
  r.run = pica::vsh_run(g, v, in, r.out);
  char* src = nullptr;
  uint32_t inputs;
  r.glsl = pica::vsh_glsl(g, v, &src, &inputs);
  CHECK((r.glsl == pica::kNumRegs) == (src != nullptr));
  free(src);
  return r;
}

// Program with integer uniform `index` = (x, y, z), constants c10-c15 and c20-c23 for LOOP.
Run run_loop(const uint32_t* code, uint32_t n, uint32_t index, uint32_t x, uint32_t y,
             uint32_t z, uint32_t bools = 0) {
  pica::Gpu g;
  load(g, code, n, kD, 1);
  uniforms(g);
  const uint32_t at[8] = {10, 11, 12, 13, 14, 15, 20, 21};
  const float val[8] = {0, 10, 0, 20, 0, 30, 0, 3};
  for (uint32_t k = 0; k < 8; ++k) uniform(g, at[k], val[k], val[k], val[k], val[k]);
  uniform(g, 22, 4, 4, 4, 4);
  uniform(g, 23, 5, 5, 5, 5);
  int_uniform(g, index, x, y, z);
  config(g, 0, bools, 7, kMap);
  pica::VshConfig v;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
  float in[16][4] = {};
  Run r;
  memset(&r, 0, sizeof r);
  r.run = pica::vsh_run(g, v, in, r.out);
  char* src = nullptr;
  uint32_t inputs;
  r.glsl = pica::vsh_glsl(g, v, &src, &inputs);
  CHECK((r.glsl == pica::kNumRegs) == (src != nullptr));
  free(src);
  return r;
}

}  // namespace

int main() {
  // Program B, three ways through it.
  // cmp = (1 < 2, 2 >= 1) = (true, true): the body, the CALL (its IF taken: cmp.x), b3 set.
  const float a[4] = {2, 1, 0, 0};
  Run r = run(kCodeB, sizeof kCodeB / 4, 0x8, a);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 10, 10, 10, 10) && vec_is(r.out[1], 2, 1, 0, 0));
  CHECK(vec_is(r.out[2], 30, 30, 30, 30) && vec_is(r.out[3], 12, 11, 10, 10));
  // cmp = (1 < 0, 2 >= 5) = (false, false): the else part; b3 clear: IFU's else part.
  const float b[4] = {0, 5, 0, 0};
  r = run(kCodeB, sizeof kCodeB / 4, 0, b);
  CHECK(r.run == pica::kNumRegs && vec_is(r.out[0], 20, 20, 20, 20));
  CHECK(vec_is(r.out[1], 0, 0, 0, 0) && vec_is(r.out[2], 0, 0, 0, 0));
  CHECK(vec_is(r.out[3], 30, 30, 30, 30));
  // cmp = (true, false): AND fails, the else part.
  const float e[4] = {2, 5, 0, 0};
  r = run(kCodeB, sizeof kCodeB / 4, 0x8, e);
  CHECK(r.run == pica::kNumRegs && vec_is(r.out[0], 20, 20, 20, 20));
  CHECK(vec_is(r.out[3], 12, 15, 10, 10));

  // The comparisons and conditions: CMP c0, v0 with each operator in x and y, then IFC with each
  // CONDOP and reference; o0.x = 1 when the IF's body runs.
  const float v0[4] = {1, 3, 0, 0};  // against c0 = (1, 2, ...): x equal, y greater
  const bool want_x[6] = {true, false, false, true, false, true};   // 1 ? 1: EQ NE LT LE GT GE
  const bool want_y[6] = {false, true, true, true, false, false};   // 2 ? 3
  for (uint32_t op = 0; op < 6; ++op)
    for (uint32_t condop = 0; condop < 4; ++condop)
      for (uint32_t ref = 0; ref < 4; ++ref) {
        const uint32_t code[] = {cmp(op, op, c(0), v(0), 0),
                                 ifc(condop, ref & 1, ref >> 1, 4, 0),
                                 f1(kMov, o(0), c(1), 0, 0), kNop, kEnd};
        r = run(code, 5, 0, v0);
        const bool x = want_x[op] == bool(ref & 1), y = want_y[op] == bool(ref >> 1);
        const bool taken = condop == 0 ? x || y : condop == 1 ? x && y : condop == 2 ? x : y;
        CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
        CHECK(r.out[0][0] == (taken ? 10 : 0));
      }
  // IFU reads its bool: b15 set, b14 clear.
  const uint32_t bools[] = {ifu(15, 3, 0), f1(kMov, o(0), c(1), 0, 0), kNop,
                            ifu(14, 6, 0), f1(kMov, o(1), c(1), 0, 0), kNop, kEnd};
  r = run(bools, 7, 0x8000, v0);
  CHECK(r.run == pica::kNumRegs && r.out[0][0] == 10 && r.out[1][0] == 0);

  // CALLU b3: the function [4, 7) runs when b3 is set, and does nothing when it is clear.
  const uint32_t code_callu[] = {
      callu(3, 4, 3),                  f1(kMov, o(1), c(1), 0, 0), kEnd,
      kNop,                            f1(kMov, o(0), c(1), 0, 0), f1(kAdd, o(2), c(1), v(0), 0),
      kNop};
  r = run(code_callu, 7, 0x8, a);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 10, 10, 10, 10) && vec_is(r.out[1], 10, 10, 10, 10));
  CHECK(vec_is(r.out[2], 12, 11, 10, 10));
  r = run(code_callu, 7, 0, a);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 0, 0, 0, 0) && vec_is(r.out[1], 10, 10, 10, 10));
  CHECK(vec_is(r.out[2], 0, 0, 0, 0));

  // CALLC CONDOP X REFX 1: the function [5, 8) runs when cmp.x (<) is true, else nothing.
  const uint32_t code_callc[] = {
      cmp(2, 5, c(0), v(0), 0),        callc(2, 1, 0, 5, 3), f1(kMov, o(1), c(1), 0, 0),
      kEnd,                            kNop,                  f1(kMov, o(0), c(1), 0, 0),
      f1(kAdd, o(2), c(1), v(0), 0),   kNop};
  r = run(code_callc, 8, 0, a);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 10, 10, 10, 10) && vec_is(r.out[1], 10, 10, 10, 10));
  CHECK(vec_is(r.out[2], 12, 11, 10, 10));
  r = run(code_callc, 8, 0, b);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 0, 0, 0, 0) && vec_is(r.out[1], 10, 10, 10, 10));
  CHECK(vec_is(r.out[2], 0, 0, 0, 0));

  // LOOP: INT0.x = 2 (three iterations), aL = 1 + k * 2, indexing c11, c13, c15 = 10, 20, 30.
  const uint32_t code_loop[] = {
      loop(0, 2),                      f1(kMov, vt::r(1), c(10), 0, 0, 3),
      f1(kAdd, vt::r(0), vt::r(0), vt::r(1), 0),   f1(kMov, o(0), vt::r(0), 0, 0), kEnd};
  r = run_loop(code_loop, 5, 0, 2, 1, 2);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 60, 60, 60, 60));

  // A LOOP inside a CALL, its target the function's second-to-last instruction: INT1.x = 2,
  // aL = 1 + k, indexing c21, c22, c23 = 3, 4, 5; the function returns after the loop and the
  // NOP that follows its target.
  const uint32_t code_loop_call[] = {
      call(8, 4), f1(kMov, o(0), vt::r(0), 0, 0), kEnd,
      kNop,       kNop,                           kNop,
      kNop,       kNop,                           loop(1, 10),
      f1(kMov, vt::r(1), c(20), 0, 0, 3),         f1(kAdd, vt::r(0), vt::r(0), vt::r(1), 0),
      kNop};
  r = run_loop(code_loop_call, 12, 1, 2, 1, 1);
  CHECK(r.run == pica::kNumRegs && r.glsl == pica::kNumRegs);
  CHECK(vec_is(r.out[0], 12, 12, 12, 12));

  // An IF whose body's last instruction is a LOOP target, with an else part: the page's control
  // flow sends the incremented PC to every stack, so the IF entry pops at the first loop back
  // (LOOP still wins the PC); on the final iteration it is gone, and the PC goes on at the
  // instruction after the target, the else part. o1 = 10 + 10 from the loop, o0 = 30 from the
  // else part. The translation stops at the LOOP, whose earlier iteration changes the flow.
  const uint32_t code_loop_if[] = {
      ifu(0, 5, 1),                    // 0 IFU b0: body [1, 5), else [5, 6)
      loop(0, 4),                      // 1 LOOP i0, DST 4: body [2, 5), INT0.x = 1
      f1(kAdd, vt::r(0), c(1), vt::r(0), 0),  // 2 r0 += 10
      kNop,                            // 3
      f1(kMov, o(1), vt::r(0), 0, 0),  // 4 loop target: o1 = r0
      f1(kMov, o(0), c(3), 0, 0),      // 5 else part: o0 = 30
      kEnd};                           // 6
  r = run_loop(code_loop_if, 7, 0, 1, 0, 0, 1);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 30, 30, 30, 30) && vec_is(r.out[1], 20, 20, 20, 20));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 1 frame 0"));

  // A CALL whose function's last instruction is a LOOP target: the CALL entry pops at the first
  // loop back (LOOP still wins the PC), so the final iteration leaves the loop at the word after
  // the function instead of returning: o2 = 10 + 10, o0 = 30 from that next word, o1 stays 0.
  // The translation stops at the LOOP.
  const uint32_t code_loop_call_end[] = {
      call(4, 3),                      // 0 CALL function [4, 7)
      f1(kMov, o(1), vt::r(0), 0, 0),  // 1 caller after return: o1 = r0
      f1(kMov, o(0), c(2), 0, 0),      // 2 caller: o0 = 20
      kEnd,                            // 3
      loop(0, 6),                      // 4 function: LOOP i0, DST 6 (last function word)
      f1(kAdd, vt::r(0), c(1), vt::r(0), 0),  // 5 r0 += 10
      f1(kMov, o(2), vt::r(0), 0, 0),  // 6 loop target: o2 = r0
      f1(kMov, o(0), c(3), 0, 0),      // 7 after the function: o0 = 30
      kEnd};                           // 8
  r = run_loop(code_loop_call_end, 9, 0, 1, 0, 0);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 30, 30, 30, 30) && vec_is(r.out[1], 0, 0, 0, 0) &&
        vec_is(r.out[2], 20, 20, 20, 20));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 4 frame 0"));

  // A CALL at a LOOP's target: on an earlier repetition the LOOP's PC update (highest priority)
  // suppresses the CALL's jump, so only the final repetition enters the function. INT0.x = 1:
  // r0 becomes 20 in the two passes, then the function adds r0 to r1 once, so o0 = 20. The
  // translation stops at the LOOP.
  const uint32_t code_loop_call_dst[] = {
      loop(0, 2),                                 // 0 LOOP i0, DST 2
      f1(kAdd, vt::r(0), c(1), vt::r(0), 0),     // 1 r0 += 10
      call(5, 2),                                 // 2 CALL [5, 7) at the LOOP target
      f1(kMov, o(0), vt::r(1), 0, 0),            // 3 o0 = r1
      kEnd,                                       // 4
      f1(kAdd, vt::r(1), vt::r(1), vt::r(0), 0), // 5 r1 += r0
      kNop};                                      // 6
  r = run_loop(code_loop_call_dst, 7, 0, 1, 0, 0);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 20, 20, 20, 20));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 0 frame 0"));

  // An IF at a LOOP's target, its condition false: on the earlier repetition the false branch's
  // jump to DST is suppressed by the LOOP's repeat; on the final repetition it takes the else
  // part. INT0.x = 1: r0 becomes 20 in the two passes, the final IF goes to the else part:
  // o0 = c2 = 20, then o1 = r0 = 20. The translation stops at the LOOP.
  const uint32_t code_loop_if_dst[] = {
      loop(0, 3),                              // 0 LOOP i0, DST 3
      f1(kAdd, vt::r(0), c(1), vt::r(0), 0),  // 1 r0 += 10
      kNop,                                    // 2
      ifu(0, 5, 1),                            // 3 IFU b0 clear at the LOOP target
      f1(kMov, o(2), c(3), 0, 0),              // 4 then part (not taken)
      f1(kMov, o(0), c(2), 0, 0),              // 5 else part: o0 = 20
      f1(kMov, o(1), vt::r(0), 0, 0),          // 6 o1 = r0
      kEnd};                                   // 7
  r = run_loop(code_loop_if_dst, 8, 0, 1, 0, 0, 0);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 20, 20, 20, 20) && vec_is(r.out[1], 20, 20, 20, 20) &&
        vec_is(r.out[2], 0, 0, 0, 0));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 0 frame 0"));
  // The same with the condition true: the final iteration runs the then part [4, 5), skips the
  // else part [5, 6), then sets o1: o2 = 30, o0 = 0, o1 = 20. Still stops at the LOOP.
  r = run_loop(code_loop_if_dst, 8, 0, 1, 0, 0, 1);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 0, 0, 0, 0) && vec_is(r.out[2], 30, 30, 30, 30) &&
        vec_is(r.out[1], 20, 20, 20, 20));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 0 frame 0"));

  // A CALL inside a LOOP whose function ends at the LOOP's target: on the earlier repetition
  // the LOOP's PC update wins over the CALL's return at the target, so the instruction after the
  // CALL (word 2) runs only on the final repetition. INT0.x = 1: the final pass sets r0 = 10
  // once, then goes on past the target, so o0 = 10; the translation stops at the LOOP.
  const uint32_t code_loop_call_ends_at_dst[] = {
      loop(0, 5),                      // 0 LOOP i0, DST 5
      call(4, 2),                      // 1 CALL [4, 6); its end is the LOOP target
      f1(kAdd, vt::r(0), c(1), vt::r(0), 0),  // 2 r0 += 10
      kNop,                            // 3
      kNop,                            // 4 function
      kNop,                            // 5 function end = LOOP target
      f1(kMov, o(0), vt::r(0), 0, 0),  // 6 o0 = r0
      kEnd};                           // 7
  r = run_loop(code_loop_call_ends_at_dst, 8, 0, 1, 0, 0);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 10, 10, 10, 10));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 0 frame 0"));

  // A LOOP whose DST leaves its CALL's function: vsh_run follows the page's stacks, the CALL
  // returns at its end before the loop target is reached (o0 = c1 = 10); the translation stops at
  // the LOOP because its body would leave the function.
  const uint32_t code_loop_outside[] = {
      call(3, 3),                              // 0 CALL [3, 6)
      f1(kMov, o(0), c(1), 0, 0),              // 1 o0 = 10
      kEnd,                                    // 2
      loop(0, 7),                              // 3 function: LOOP DST 7 outside [3, 6)
      f1(kAdd, vt::r(0), c(1), vt::r(0), 0),  // 4
      kNop};                                   // 5
  r = run_loop(code_loop_outside, 6, 0, 0, 0, 0);
  CHECK(r.run == pica::kNumRegs && r.glsl != pica::kNumRegs);
  CHECK(vec_is(r.out[0], 10, 10, 10, 10));
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader LOOP (0x29) at word 3 frame 0"));

  // aL outside a LOOP, here after one, stops by name in both.
  const uint32_t code_al_after[] = {loop(0, 1), f1(kMov, vt::r(1), c(10), 0, 0),
                                     f1(kMov, o(0), c(10), 0, 0, 3), kEnd};
  r = run_loop(code_al_after, 4, 0, 0, 0, 0);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader MOV (0x13) at word 2 frame 0"));

  // Five nested LOOPs: the LOOP stack holds 4, so the fifth stops in both.
  const uint32_t loops5[] = {loop(0, 9), loop(0, 8), loop(0, 7), loop(0, 6), loop(0, 5),
                             kNop,       kNop,       kNop,       kNop,       kNop,
                             kEnd};
  r = run(loops5, 11, 0, a);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader LOOP (0x29) at word 4 frame 0"));

  // Flow the translation cannot express. The page's stacks decide what the interpreter does.
  // A CALL as the last instruction of an IF's body: after it, the IF stack pops (it has the
  // higher priority) and the CALL's jump is lost: o0 is never written.
  const uint32_t last_call[] = {ifu(0, 3, 0), kNop, call(5, 1), kEnd, kNop,
                                f1(kMov, o(0), c(1), 0, 0)};
  r = run(last_call, 6, 1, v0);
  CHECK(r.run == pica::kNumRegs && r.out[0][0] == 0);
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader CALL (0x24) at word 2 frame 0"));
  // An IF whose else part ends where the enclosing IF's body ends: one pop per instruction, so
  // after the inner body the hardware goes on into the outer else part (o3 written).
  const uint32_t shared_end[] = {ifu(0, 5, 1), ifu(1, 3, 2), f1(kMov, o(0), c(1), 0, 0),
                                 f1(kMov, o(1), c(1), 0, 0), f1(kMov, o(2), c(1), 0, 0),
                                 f1(kMov, o(3), c(1), 0, 0), kEnd};
  r = run(shared_end, 7, 3, v0);
  CHECK(r.run == pica::kNumRegs && r.out[0][0] == 10 && r.out[1][0] == 0 && r.out[3][0] == 10);
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader MOV (0x13) at word 2 frame 0"));
  // An IF body that ends where its function ends: both stacks pop after word 5, the IF's PC wins,
  // so the hardware goes on at word 6 (o1) and never returns to the caller (o2 not written).
  const uint32_t both[] = {call(3, 3), f1(kMov, o(2), c(1), 0, 0), kEnd, ifu(0, 6, 0), kNop,
                           kNop, f1(kMov, o(1), c(1), 0, 0), kEnd};
  r = run(both, 8, 1, v0);
  CHECK(r.run == pica::kNumRegs && r.out[1][0] == 10 && r.out[2][0] == 0);
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader IFU (0x27) at word 3 frame 0"));
  // An inner IF that ends where its outer body ends, without else parts: the outer entry is left
  // on the stack on one path of the outer IF and not on the other.
  const uint32_t stale[] = {ifu(0, 3, 0), ifu(1, 3, 0), f1(kMov, o(0), c(1), 0, 0), kEnd};
  r = run(stale, 4, 3, v0);
  CHECK(r.run == pica::kNumRegs && r.out[0][0] == 10);
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader IFU (0x27) at word 0 frame 0"));
  // An IF with an empty body, an END inside a CALL's function, a CALL of no instructions, an IF
  // whose else part runs past the enclosing body: the translation stops at the instruction.
  const uint32_t empty[] = {ifu(0, 1, 1), f1(kMov, o(0), c(1), 0, 0), kEnd};
  r = run(empty, 3, 1, v0);
  CHECK(r.run == pica::kNumRegs && r.out[0][0] == 0);
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader IFU (0x27) at word 0 frame 0"));
  const uint32_t end_in_call[] = {call(2, 1), kEnd, kEnd};
  r = run(end_in_call, 3, 0, v0);
  CHECK(r.run == pica::kNumRegs);
  CHECK(vsh_line_is(r.glsl, "pica: STOP vertex shader END (0x22) at word 2 frame 0"));
  const uint32_t no_call[] = {call(2, 0), kEnd, kEnd};
  CHECK(vsh_line_is(run(no_call, 3, 0, v0).glsl,
                    "pica: STOP vertex shader CALL (0x24) at word 0 frame 0"));
  const uint32_t past[] = {ifu(0, 4, 0), ifu(1, 3, 3), kNop, kNop, kNop, kNop, kEnd};
  CHECK(vsh_line_is(run(past, 7, 3, v0).glsl,
                    "pica: STOP vertex shader IFU (0x27) at word 1 frame 0"));

  // What stops both: nine nested IFs (the IF stack holds 8), five nested CALLs (4), the CALL
  // stack popped four times at once (the page's hardware bug), a comparison 6, a range past the
  // code memory.
  uint32_t nine[20];
  for (uint32_t k = 0; k < 9; ++k) nine[k] = ifu(0, 18 - k, 0);
  for (uint32_t k = 9; k < 19; ++k) nine[k] = kNop;
  nine[19] = kEnd;
  r = run(nine, 20, 1, v0);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader IFU (0x27) at word 8 frame 0"));
  const uint32_t five[] = {call(2, 2), kEnd,       call(4, 2), kNop, call(6, 2), kNop,
                           call(8, 2), kNop,       call(10, 2), kNop, kNop,      kNop};
  r = run(five, 12, 0, v0);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader CALL (0x24) at word 8 frame 0"));
  const uint32_t four[] = {call(2, 2), kEnd,       kNop,      call(4, 2), kNop, call(6, 2),
                           kNop,       call(8, 2), kNop,      f1(kMov, o(0), c(1), 0, 0)};
  r = run(four, 10, 0, v0);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader MOV (0x13) at word 9 frame 0"));
  const uint32_t six[] = {cmp(6, 0, c(0), v(0), 0), kEnd};
  r = run(six, 2, 0, v0);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader CMP (0x2F) at word 0 frame 0"));
  const uint32_t out_of_code[] = {ifu(0, 510, 3), kEnd};
  r = run(out_of_code, 2, 1, v0);
  CHECK(r.run == r.glsl);
  CHECK(vsh_line_is(r.run, "pica: STOP vertex shader IFU (0x27) at word 0 frame 0"));
  return pass("flow");
}
