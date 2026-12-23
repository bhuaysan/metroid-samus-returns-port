// The vertex shader: configuration, GLSL ES translation and the reference interpreter (vsh.h).
// Pages: https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set and
// https://www.3dbrew.org/wiki/GPU/Internal_Registers.
#include "vsh.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace pica {
namespace {

// "Instructions" (3dbrew GPU/Shader Instruction Set): the 64 opcodes, nullptr where the
// page lists "???"; 0x2E-0x2F are both CMP, 0x30-0x37 MADI, 0x38-0x3F MAD.
const char* const kOpNames[64] = {
    "ADD",   "DP3",  "DP4",  "DPH",    "DST",  "EX2",   "LG2",   "LITP",    "MUL",  "SGE",
    "SLT",   "FLR",  "MAX",  "MIN",    "RCP",  "RSQ",   nullptr, nullptr,   "MOVA", "MOV",
    nullptr, nullptr, nullptr, nullptr, "DPHI", "DSTI", "SGEI",  "SLTI",    nullptr, nullptr,
    nullptr, nullptr, "BREAK", "NOP",  "END",  "BREAKC", "CALL", "CALLC",  "CALLU", "IFU",
    "IFC",   "LOOP", "EMIT", "SETEMIT", "JMPC", "JMPU", "CMP",   "CMP",     "MADI", "MADI",
    "MADI",  "MADI", "MADI", "MADI",   "MADI", "MADI",  "MAD",   "MAD",     "MAD",  "MAD",
    "MAD",   "MAD",  "MAD",  "MAD"};

// The opcodes runtime/pica implements; every other one stops by name.
constexpr uint32_t kAdd = 0x00, kDp3 = 0x01, kDp4 = 0x02, kMul = 0x08, kMax = 0x0C, kMin = 0x0D,
                   kRcp = 0x0E, kRsq = 0x0F, kMova = 0x12, kMov = 0x13, kNop = 0x21, kEnd = 0x22,
                   kMad = 0x38;
constexpr uint32_t kCall = 0x24, kCallc = 0x25, kCallu = 0x26, kIfu = 0x27, kIfc = 0x28,
                   kLoop = 0x29, kCmp = 0x2E;

// One instruction, decoded ("Instruction formats", "Operand descriptors"):
//   format 1 (ADD, DP3, DP4, MUL, MAX) and 1u (RCP, RSQ, MOVA, MOV, no SRC2): bits 0-6 the
//     descriptor, 7-11 SRC2, 12-18 SRC1, 19-20 IDX_1, 21-25 DST, 26-31 the opcode;
//   format 5 (MAD, opcodes 0x38-0x3F): bits 0-4 the descriptor, 5-9 SRC3, 10-16 SRC2, 17-21
//     SRC1, 22-23 IDX_2, 24-28 DST;
//   the descriptor: bits 0-3 the destination mask (bit 3 x, 2 y, 1 z, 0 w), 4 SRC1's negation,
//     5-12 its component selector, 13 and 14-21 SRC2's, 22 and 23-30 SRC3's; a selector holds
//     component 0's source in bits 6-7, 1's in 4-5, 2's in 2-3, 3's in 0-1 (0 x, 1 y, 2 z, 3 w).
//   format 1c (CMP, opcodes 0x2E-0x2F): format 1's descriptor, SRC2, SRC1 and IDX_1, bits 21-23
//     CMPY, 24-26 CMPX, the comparisons for the sources' y and x;
//   format 2 (CALL, CALLC, IFC) and 3 (CALLU, IFU, LOOP): bits 0-7 NUM, 10-21 DST, the target
//     word; format 2 bits 22-23 CONDOP, 24 REFY, 25 REFX; format 3 bits 22-25 the bool uniform
//     or (LOOP) integer uniform.
// A source is v0-v15 (0x00-0x0F), r0-r15 (0x10-0x1F) or c0-c95 (0x20-0x7F); a destination o0-o15
// (0x00-0x0F) or r0-r15 (0x10-0x1F). `rel` is the source that the address register IDX
// (0 none, 1 a0.x, 2 a0.y, 3 aL) applies to: the one with 7 bits.
struct Ins {
  uint32_t op, dst, mask, n, rel, idx;
  uint32_t src[3], swz[3];
  bool neg[3];
  uint32_t cmpx, cmpy, to, num, condop, refx, refy, b;
};

bool decode(const ShaderMemory& m, uint32_t pc, Ins* i) {
  const uint32_t w = m.code[pc];
  memset(i, 0, sizeof *i);
  i->op = w >> 26 >= kMad ? kMad : w >> 26 == kCmp + 1 ? kCmp : w >> 26;
  uint32_t desc;
  switch (i->op) {
    case kCmp:
      desc = m.opdesc[w & 0x7F];
      i->n = 2;
      i->src[0] = w >> 12 & 0x7F;
      i->src[1] = w >> 7 & 0x1F;
      i->idx = w >> 19 & 3;
      i->cmpy = w >> 21 & 7;
      i->cmpx = w >> 24 & 7;
      break;
    case kCall: case kCallc: case kCallu: case kIfu: case kIfc: case kLoop:
      i->num = w & 0xFF;
      i->to = w >> 10 & 0xFFF;
      if (i->op == kLoop) {
        i->b = w >> 22 & 0xF;
        return true;
      }
      i->condop = w >> 22 & 3;
      i->refy = w >> 24 & 1;
      i->refx = w >> 25 & 1;
      i->b = w >> 22 & 0xF;
      return true;
    case kAdd: case kDp3: case kDp4: case kMul: case kMax: case kMin:
    case kRcp: case kRsq: case kMova: case kMov:
      desc = m.opdesc[w & 0x7F];
      i->n = i->op >= kRcp ? 1 : 2;
      i->src[0] = w >> 12 & 0x7F;
      i->src[1] = w >> 7 & 0x1F;
      i->idx = w >> 19 & 3;
      i->dst = w >> 21 & 0x1F;
      break;
    case kMad:
      desc = m.opdesc[w & 0x1F];
      i->n = 3;
      i->src[0] = w >> 17 & 0x1F;
      i->src[1] = w >> 10 & 0x7F;
      i->src[2] = w >> 5 & 0x1F;
      i->idx = w >> 22 & 3;
      i->rel = 1;
      i->dst = w >> 24 & 0x1F;
      break;
    case kNop: case kEnd:
      return true;
    default:
      return false;
  }
  i->mask = desc & 0xF;
  for (uint32_t s = 0; s < 3; ++s) {
    i->neg[s] = (desc >> (4 + 9 * s) & 1) != 0;
    i->swz[s] = desc >> (5 + 9 * s) & 0xFF;
  }
  // "It is only possible to use address registers on constant registers, attempting to use them
  // on input attribute or temporary registers results in the address register being ignored".
  if (i->src[i->rel] < 0x20) i->idx = 0;
  return true;
}

// Why an instruction stops although its opcode is implemented: a comparison 6 or 7 ("??",
// "6 and 7 seem to always return true"); a CALL or IF whose range leaves the code memory; a
// LOOP whose target leaves the code memory or names an integer uniform beyond i0-i3. Whether a
// source with aL is inside a LOOP is checked where the control stacks are known.
bool runnable(const Ins& i) {
  if (i.cmpx >= 6 || i.cmpy >= 6) return false;
  if (i.op == kLoop) return i.b < 4 && i.to < kShaderCodeWords;
  if (i.op == kCall || i.op == kCallc || i.op == kCallu || i.op == kIfu || i.op == kIfc)
    return i.to + i.num <= kShaderCodeWords;
  return true;
}

// The flow-control stacks of "Control Flow" ("4-deep CALL stack", "8-deep IF stack", "4-deep
// LOOP stack"): an IF or CALL entry pops when its stack's copy of the PC reaches `at`, and the
// copy goes on at `to`; a LOOP entry with `left` iterations remaining jumps back to `to` when
// the PC reaches `at` (after incrementing aL by `step`), and pops when none remain.
struct Flow {
  uint32_t ifs, calls, loops;
  uint32_t if_at[8], if_to[8], call_at[4], call_to[4];
  uint32_t loop_at[4], loop_to[4], loop_left[4], loop_step[4];
};

// Whether two flows hold the same IF and CALL stacks (the LOOP stack changes between iterations).
bool same_if_call(const Flow& a, const Flow& b) {
  if (a.ifs != b.ifs || a.calls != b.calls) return false;
  for (uint32_t k = 0; k < a.ifs; ++k)
    if (a.if_at[k] != b.if_at[k] || a.if_to[k] != b.if_to[k]) return false;
  for (uint32_t k = 0; k < a.calls; ++k)
    if (a.call_at[k] != b.call_at[k] || a.call_to[k] != b.call_to[k]) return false;
  return true;
}

bool same(const Flow& a, const Flow& b) {
  if (!same_if_call(a, b) || a.loops != b.loops) return false;
  for (uint32_t k = 0; k < a.loops; ++k)
    if (a.loop_at[k] != b.loop_at[k] || a.loop_to[k] != b.loop_to[k] ||
        a.loop_left[k] != b.loop_left[k] || a.loop_step[k] != b.loop_step[k])
      return false;
  return true;
}

// Whether `after` is `before` after one non-final iteration of the top LOOP: the same IF and CALL
// stacks, the same LOOP entries and one fewer iteration left on the top one.
bool same_after_repeat(const Flow& after, const Flow& before) {
  if (!same_if_call(after, before) || after.loops != before.loops || after.loops == 0) return false;
  for (uint32_t k = 0; k < after.loops; ++k) {
    if (after.loop_at[k] != before.loop_at[k] || after.loop_to[k] != before.loop_to[k] ||
        after.loop_step[k] != before.loop_step[k])
      return false;
    const uint32_t want =
        k + 1 == after.loops ? before.loop_left[k] - 1 : before.loop_left[k];
    if (after.loop_left[k] != want) return false;
  }
  return true;
}

// An IF's push ("executes instructions until DST, then jumps to DST+NUM") and a CALL's ("Jumps to
// DST and executes instructions until it reaches DST+NUM instructions", then returns after the
// CALL). False on a full stack: "A stack overflow discards the oldest element", which runtime/pica
// does not do; it stops.
bool push_if(Flow& f, uint32_t at, uint32_t to) {
  if (f.ifs == 8) return false;
  f.if_at[f.ifs] = at;
  f.if_to[f.ifs++] = to;
  return true;
}
bool push_call(Flow& f, uint32_t at, uint32_t to) {
  if (f.calls == 4) return false;
  f.call_at[f.calls] = at;
  f.call_to[f.calls++] = to;
  return true;
}
// A LOOP's push: total iterations INT.x + 1, of which `left` remain after the first.
bool push_loop(Flow& f, uint32_t at, uint32_t to, uint32_t left, uint32_t step) {
  if (f.loops == 4) return false;
  f.loop_at[f.loops] = at;
  f.loop_to[f.loops] = to;
  f.loop_left[f.loops] = left;
  f.loop_step[f.loops++] = step;
  return true;
}

constexpr uint32_t kNoJump = 0xFFFFFFFF;

// The PC after the instruction at `pc`, whose push is on `f` already and whose jump (a CALL's, a
// false IF's, taken as the page's JMP) is `jump` or kNoJump; pops what pops: "After every
// instruction but before JMP takes effect, the PC is incremented and a copy is sent to each stack.
// Each stack is checked against its copy of the PC. If an entry is popped from the stack, the
// copied PC is updated and used for the next check of this stack, although the IF/LOOP stacks can
// each only pop one entry per instruction, whereas the CALL stack is checked again until it doesn't
// match or the stack is empty. The updated PC copy with the highest priority wins: LOOP (highest),
// IF, CALL, JMP, original PC (lowest)." kNoJump where "If the CALL stack is popped four times in a
// row, the fourth update to its copy of the PC is missed (the third PC update will be
// propagated). Probably a hardware bug."
uint32_t next_pc(Flow& f, uint32_t pc, uint32_t jump, int32_t* al = nullptr) {
  const uint32_t n = pc + 1;
  uint32_t if_pc = n, call_pc = n, pops = 0, loop_pc = n;
  bool loop_repeat = false;
  if (f.loops != 0 && f.loop_at[f.loops - 1] == n) {
    const uint32_t top = f.loops - 1;
    if (al) *al += int32_t(f.loop_step[top]);
    if (f.loop_left[top] != 0) {
      --f.loop_left[top];
      loop_pc = f.loop_to[top];
      loop_repeat = true;
    } else {
      --f.loops;
    }
  }
  // The IF and CALL stacks are checked at n whether or not the LOOP repeats; the updated PC
  // of the highest priority wins below.
  const bool if_pop = f.ifs != 0 && f.if_at[f.ifs - 1] == n;
  if (if_pop) if_pc = f.if_to[--f.ifs];
  while (f.calls != 0 && f.call_at[f.calls - 1] == call_pc) {
    call_pc = f.call_to[--f.calls];
    ++pops;
  }
  if (pops >= 4) return kNoJump;
  return loop_repeat ? loop_pc : if_pop ? if_pc : pops ? call_pc : jump != kNoJump ? jump : n;
}

// A growing text, for the GLSL source. A host without the memory for it ends the process.
struct Text {
  char* p = nullptr;
  size_t n = 0, cap = 0;
  ~Text() { free(p); }
};

__attribute__((format(printf, 2, 3))) void put(Text& t, const char* format, ...) {
  for (;;) {
    va_list args;
    va_start(args, format);
    const int k = vsnprintf(t.p ? t.p + t.n : nullptr, t.p ? t.cap - t.n : 0, format, args);
    va_end(args);
    if (k < 0) abort();
    if (t.p && t.n + size_t(k) < t.cap) {
      t.n += size_t(k);
      return;
    }
    t.cap = (t.cap + size_t(k) + 1) * 2;
    t.p = static_cast<char*>(realloc(t.p, t.cap));
    if (t.p == nullptr) abort();
  }
}

// `t` becomes a copy of `from`; whether two texts are the same (an empty one has no bytes).
void copy(Text& t, const Text& from) {
  t.n = 0;
  if (from.n != 0) put(t, "%s", from.p);
}
bool same(const Text& a, const Text& b) {
  return a.n == b.n && (a.n == 0 || memcmp(a.p, b.p, a.n) == 0);
}

const char kXyzw[] = "xyzw";

// Source `s` of `i` in GLSL: register, swizzle, negation. The address register's offset goes
// through crel() (the page's "Relative addressing" rules, in the header below).
void source(Text& t, const Ins& i, uint32_t s, uint32_t* inputs) {
  const uint32_t raw = i.src[s];
  put(t, "%s", i.neg[s] ? "-" : "");
  if (raw < 0x10) {
    put(t, "v%u", raw);
    *inputs |= 1u << raw;
  } else if (raw < 0x20) {
    put(t, "r%u", raw - 0x10);
  } else if (s == i.rel && i.idx != 0) {
    if (i.idx == 3)
      put(t, "crel(%u, aL)", raw - 0x20);
    else
      put(t, "crel(%u, a0.%c)", raw - 0x20, i.idx == 1 ? 'x' : 'y');
  } else {
    put(t, "c[%u]", raw - 0x20);
  }
  put(t, ".%c%c%c%c", kXyzw[i.swz[s] >> 6 & 3], kXyzw[i.swz[s] >> 4 & 3],
      kXyzw[i.swz[s] >> 2 & 3], kXyzw[i.swz[s] & 3]);
}

// One arithmetic instruction as a GLSL statement: the value as a vec4, its masked components
// written. Every product is the PICA's, not IEEE's: the page's "Floating-Point Behavior" table
// gives "inf * 0" = "0", "Including inside MUL, MAD, DP4, etc.", and "NaN * 0" = "NaN"; so a
// product of 0 and an infinity is 0 (pmul(), pdot3(), pdot4() in GLSL, pmul() in the
// interpreter), any other is IEEE's. ASSUMPTION: this also holds for a value produced by
// rcp(0)/rsq(0), where a later 0 product is 0 rather than NaN; flips if a 3DS frame shows NaN.
// Semantics per "Instructions": DP3/DP4 write the dot product to every component, RCP
// and RSQ use SRC1's first component, MAX is "max violates IEEE but match GLSL spec" (the
// page's results: max(0, NaN) = NaN, max(NaN, 0) = 0, i.e. SRC1 > SRC2 ? SRC1 : SRC2), MIN is
// "DST[i] = MIN(SRC1[i], SRC2[i])" (the page's "min violates IEEE but match GLSL spec" results:
// min(0, NaN) = NaN, min(NaN, 0) = 0, i.e. SRC1 < SRC2 ? SRC1 : SRC2), MAD is SRC1 * SRC2 +
// SRC3, MOVA "Casts the float value given by SRC1 to an integer (truncating the fractional
// part) and assigns the result to (a0.x, a0.y, _, _), respecting the destination component
// mask".
// The components of r0-r15 that may hold an infinity where the instruction runs (bit 4 * reg +
// component, x first; taint_after() below). A product reads through pmul()/pdot3()/pdot4() only
// when both factors have a component among them, through pmulf()/pdot3f()/pdot4f() when one
// has (the other is finite, so it cannot be the infinity); any other product is the GPU's own.
// Each wrapped product makes the program's link slower: wrapping only the components that may
// hold an infinity keeps the common case small.
bool tainted(const Ins& i, uint32_t s, uint32_t comps, uint64_t taint) {
  const uint32_t raw = i.src[s];
  if (raw < 0x10 || raw >= 0x20) return false;
  for (uint32_t c = 0; c < 4; ++c)
    if ((comps >> c & 1) && (taint >> (4 * (raw - 0x10) + (i.swz[s] >> (6 - 2 * c) & 3)) & 1))
      return true;
  return false;
}

void statement(Text& t, const Ins& i, uint32_t* inputs, uint64_t taint) {
  if (i.op == kCmp) {  // "Comparison operator": 0 EQ, 1 NE, 2 LT, 3 LE, 4 GT, 5 GE
    static const char* const kOps[6] = {"==", "!=", "<", "<=", ">", ">="};
    put(t, "  {\n    vec4 s = ");
    source(t, i, 0, inputs);
    put(t, ";\n    vec4 u = ");
    source(t, i, 1, inputs);
    put(t, ";\n    cmp = bvec2(s.x %s u.x, s.y %s u.y);\n  }\n", kOps[i.cmpx], kOps[i.cmpy]);
    return;
  }
  if (i.op == kMova) {  // SRC1 is read once, before a0.x changes: it may be indexed by a0.x
    if (!(i.mask & 0xC)) return;
    put(t, "  {\n    vec4 s = ");
    source(t, i, 0, inputs);
    put(t, ";\n");
    for (uint32_t c = 0; c < 2; ++c)
      if (i.mask >> (3 - c) & 1) put(t, "    a0.%c = mova(s.%c);\n", kXyzw[c], kXyzw[c]);
    put(t, "  }\n");
    return;
  }
  if (i.mask == 0) return;
  char mask[5] = {}, *m = mask;
  for (uint32_t c = 0; c < 4; ++c)
    if (i.mask >> (3 - c) & 1) *m++ = kXyzw[c];
  put(t, "  %s%u.%s = (", i.dst < 0x10 ? "o" : "r", i.dst & 0xF, mask);
  // The value: text, a source, text, a source, ... as each opcode puts them.
  const char* const* parts;
  static const char* const kAddParts[] = {"(", ") + (", ")"};
  static const char* const kDp3Parts[] = {"vec4(pdot3(", ", ", "))"};
  static const char* const kDp4Parts[] = {"vec4(pdot4(", ", ", "))"};
  static const char* const kMulParts[] = {"pmul(", ", ", ")"};
  static const char* const kMaxParts[] = {"vmax(", ", ", ")"};
  static const char* const kMinParts[] = {"vmin(", ", ", ")"};
  static const char* const kRcpParts[] = {"vec4(prcp((", ").x))"};
  static const char* const kRsqParts[] = {"vec4(prsq((", ").x))"};
  static const char* const kMovParts[] = {"", ""};
  static const char* const kMadParts[] = {"pmul(", ", ", ") + (", ")"};
  // One factor finite (written first): only the other one's infinity is looked for.
  static const char* const kDp3Half[] = {"vec4(pdot3f(", ", ", "))"};
  static const char* const kDp4Half[] = {"vec4(pdot4f(", ", ", "))"};
  static const char* const kMulHalf[] = {"pmulf(", ", ", ")"};
  static const char* const kMadHalf[] = {"pmulf(", ", ", ") + (", ")"};
  static const char* const kDp3Ieee[] = {"vec4(dot((", ").xyz, (", ").xyz))"};
  static const char* const kDp4Ieee[] = {"vec4(dot(", ", ", "))"};
  static const char* const kMulIeee[] = {"(", ") * (", ")"};
  static const char* const kMadIeee[] = {"(", ") * (", ") + (", ")"};
  // The components a product reads: DP3 x, y, z, DP4 all, MUL and MAD those the mask writes.
  const uint32_t read = i.op == kDp3 ? 0x7 : i.op == kDp4 ? 0xF
                        : uint32_t((i.mask >> 3 & 1) | (i.mask >> 1 & 2) | (i.mask << 1 & 4) |
                                   (i.mask << 3 & 8));
  const bool inf0 = tainted(i, 0, read, taint), inf1 = tainted(i, 1, read, taint);
  const bool product = i.op == kDp3 || i.op == kDp4 || i.op == kMul || i.op == kMad;
  const bool exact = inf0 && inf1, half = product && inf0 != inf1;
  // The order the factors are written in: the finite one first for the half forms (a product
  // is the same either way round).
  const uint32_t order[3] = {half && inf0 ? 1u : 0u, half && inf0 ? 0u : 1u, 2};
  switch (i.op) {
    case kAdd: parts = kAddParts; break;
    case kDp3: parts = exact ? kDp3Parts : half ? kDp3Half : kDp3Ieee; break;
    case kDp4: parts = exact ? kDp4Parts : half ? kDp4Half : kDp4Ieee; break;
    case kMul: parts = exact ? kMulParts : half ? kMulHalf : kMulIeee; break;
    case kMax: parts = kMaxParts; break;
    case kMin: parts = kMinParts; break;
    case kRcp: parts = kRcpParts; break;
    case kRsq: parts = kRsqParts; break;
    case kMov: parts = kMovParts; break;
    default: parts = exact ? kMadParts : half ? kMadHalf : kMadIeee; break;
  }
  for (uint32_t s = 0; s < i.n; ++s) {
    put(t, "%s", parts[s]);
    source(t, i, i.n >= 2 ? order[s] : s, inputs);
  }
  put(t, "%s).%s;\n", parts[i.n], mask);
}

// A flow instruction's condition in GLSL: IFU/CALLU's bool uniform; IFC/CALLC's "Conditions",
// CONDOP 0 "cmp.x == REFX || cmp.y == REFY", 1 the same with &&, 2 "cmp.x == REFX", 3
// "cmp.y == REFY".
void condition(Text& t, const Ins& i) {
  const char* x = i.refx ? "true" : "false";
  const char* y = i.refy ? "true" : "false";
  if (i.op == kIfu || i.op == kCallu)
    put(t, "(pica_b & %u) != 0", 1u << i.b);
  else if (i.condop < 2)
    put(t, "cmp.x == %s %s cmp.y == %s", x, i.condop == 0 ? "||" : "&&", y);
  else
    put(t, "cmp.%c == %s", i.condop == 2 ? 'x' : 'y', i.condop == 2 ? x : y);
}

// The state of one vertex in the interpreter: temporaries, outputs, the address registers, the
// comparison results.
struct State {
  float r[16][4], o[16][4];
  int32_t a0[2], aL;
  bool cmp[2];
};

bool compare(uint32_t op, float a, float b) {
  return op == 0 ? a == b : op == 1 ? a != b : op == 2 ? a < b : op == 3 ? a <= b : op == 4 ? a > b
                                                                                            : a >= b;
}

bool holds(const State& st, const VshConfig& v, const Ins& i) {
  const bool x = st.cmp[0] == (i.refx != 0), y = st.cmp[1] == (i.refy != 0);
  if (i.op == kIfu || i.op == kCallu) return (v.bools >> i.b & 1) != 0;
  return i.condop == 0 ? x || y : i.condop == 1 ? x && y : i.condop == 2 ? x : y;
}

// "Relative addressing": "If the offset is out of byte bounds (less than -128 or greater than
// 127), the offset is not applied (treated as 0). The offset is added to the constant register
// index and masked by 0x7F. If the resulting index is greater than 95, the result is (1, 1, 1,
// 1). Otherwise, the result is the value at the indexed constant register."
void read(const State& st, const VshConfig& v, const float in[16][4], const Ins& i, uint32_t s,
          float out[4]) {
  const uint32_t raw = i.src[s];
  const float* p;
  static const float kOnes[4] = {1, 1, 1, 1};
  if (raw < 0x10) {
    p = in[raw];
  } else if (raw < 0x20) {
    p = st.r[raw - 0x10];
  } else {
    int32_t a = 0;
    if (s == i.rel && i.idx != 0) a = i.idx == 3 ? st.aL : st.a0[i.idx - 1];
    if (a < -128 || a > 127) a = 0;
    const uint32_t k = uint32_t(int32_t(raw - 0x20) + a) & 0x7F;
    p = k > 95 ? kOnes : v.c[k];
  }
  for (uint32_t c = 0; c < 4; ++c) {
    const float x = p[i.swz[s] >> (6 - 2 * c) & 3];
    out[c] = i.neg[s] ? -x : x;
  }
}

// MOVA's float to integer, truncated; values beyond +-32768 (any offset there is out of byte
// bounds anyway) are clamped, NaN is 0, as the GLSL mova() below.
// The PICA's product (statement() above): 0 times an infinity is 0, the rest is IEEE's.
float pmul(float a, float b) {
  return (a == 0.0f && isinf(b)) || (b == 0.0f && isinf(a)) ? 0.0f : a * b;
}

int32_t mova(float f) {
  if (!(f == f)) return 0;
  const float t = truncf(f);
  return int32_t(t < -32768.0f ? -32768.0f : t > 32767.0f ? 32767.0f : t);
}

void execute(State& st, const VshConfig& v, const float in[16][4], const Ins& i) {
  float a[4], b[4] = {}, c[4] = {}, r[4];
  read(st, v, in, i, 0, a);
  if (i.n > 1) read(st, v, in, i, 1, b);
  if (i.n > 2) read(st, v, in, i, 2, c);
  switch (i.op) {
    case kMova:
      for (uint32_t k = 0; k < 2; ++k)
        if (i.mask >> (3 - k) & 1) st.a0[k] = mova(a[k]);
      return;
    case kCmp:
      st.cmp[0] = compare(i.cmpx, a[0], b[0]);
      st.cmp[1] = compare(i.cmpy, a[1], b[1]);
      return;
    case kDp3: case kDp4: {
      float d = pmul(a[0], b[0]) + pmul(a[1], b[1]) + pmul(a[2], b[2]);
      if (i.op == kDp4) d += pmul(a[3], b[3]);
      for (float& x : r) x = d;
      break;
    }
    case kRcp: case kRsq:
      // Of 0 and -0 both +inf (prcp()/prsq() in the GLSL, which see).
      for (float& x : r)
        x = a[0] == 0.0f ? INFINITY : i.op == kRcp ? 1.0f / a[0] : 1.0f / sqrtf(a[0]);
      break;
    default:
      for (uint32_t k = 0; k < 4; ++k)
        r[k] = i.op == kAdd   ? a[k] + b[k]
               : i.op == kMul ? pmul(a[k], b[k])
               : i.op == kMax ? (a[k] > b[k] ? a[k] : b[k])
               : i.op == kMin ? (a[k] < b[k] ? a[k] : b[k])
               : i.op == kMad ? pmul(a[k], b[k]) + c[k]
                              : a[k];
  }
  float* d = i.dst < 0x10 ? st.o[i.dst] : st.r[i.dst - 0x10];
  for (uint32_t k = 0; k < 4; ++k)
    if (i.mask >> (3 - k) & 1) d[k] = r[k];
}

// The most instructions a translation walks (each loop body once), or a vertex runs, before it
// stops: more than a program of 512 words takes without loops; nested loops past it stop.
constexpr uint32_t kSteps = 1u << 16;

// The translation's walk over the program's structure (vsh_glsl): a block of instructions
// [start, end) becomes GLSL statements, an IF an if/else of its two blocks, a CALL a call of a
// function made of its range. Along every path the walk carries the stacks the hardware holds
// (Flow) and checks after every instruction that the PC the page's rules give (next_pc) is the
// one the structure goes on at, and that the two paths of an IF leave the same stacks; where not,
// the program stops at that instruction.
enum : int { kFail, kEnded, kOn };

// Which components of r0-r15 may hold an infinity after instruction `i`, given those that may
// before it (`taint`). The page's "Floating-Point Behavior" gives the infinities of finite
// operands: "rcp(0)" and "rcp(-0)" = "+inf", "rsq(-0)" = "+inf" (and rsq(0)); of the implemented
// opcodes only RCP and RSQ make one, so what they write may be infinite, and so may every ADD,
// DP3, DP4, MUL, MAD, MAX, MIN or MOV component that reads one (an infinity carries through
// them: "max(0, +inf)" = "+inf"), through swizzles. A component written from none of these is
// finite again. block() carries the set along the paths it walks: the registers start as zeros,
// an IF leaves what either part leaves, a CALL's function is walked from each call's own set, a
// LOOP conservatively starts with every component possibly infinite.
// ASSUMPTION: the inputs v0-v15 and the uniforms c0-c95 are finite, and no sum or product of
// finite values overflows to infinity; flips if a draw's attribute or uniform is +-inf or NaN
// (vsh_run() then differs from the GL program), or a program scales values past 3.4e38 (the GL
// float's range: an IEEE overflow to inf before a product with 0).
uint64_t taint_after(const Ins& i, uint64_t taint) {
  if (i.dst < 0x10 || i.dst >= 0x20 || i.mask == 0) return taint;
  uint32_t comps = 0;  // the result's components (x = bit 0) that may be infinite
  switch (i.op) {
    case kRcp: case kRsq:
      comps = 0xF;
      break;
    case kDp3: case kDp4: {
      const uint32_t read = i.op == kDp3 ? 0x7 : 0xF;
      if (tainted(i, 0, read, taint) || tainted(i, 1, read, taint)) comps = 0xF;
      break;
    }
    case kAdd: case kMul: case kMax: case kMin: case kMov: case kMad:
      for (uint32_t c = 0; c < 4; ++c)
        for (uint32_t s = 0; s < i.n; ++s)
          if (tainted(i, s, 1u << c, taint)) comps |= 1u << c;
      break;
    default:
      return taint;
  }
  const uint64_t mask = (i.mask >> 3 & 1) | (i.mask >> 1 & 2) | (i.mask << 1 & 4) | (i.mask << 3 & 8);
  const uint32_t at = 4 * (i.dst - 0x10);
  return (taint & ~(mask << at)) | (uint64_t(comps) & mask) << at;
}

struct Walk {
  const ShaderMemory& m;
  const VshConfig& v;
  uint32_t* inputs;
  uint32_t steps = 0, stop = kNumRegs, functions = 0, loop_names = 0;
  uint64_t taint = 0;  // taint_after(): the set where the walk is
  uint32_t fn_at[kShaderCodeWords] = {}, fn_num[kShaderCodeWords] = {};
  // Per function: the sets of all its calls together. A function's text is written once, at its
  // first call, and has to hold for every call; so vsh_glsl() walks twice, and the second walk
  // (`known` the first one) writes each function from what the first walk met at all its calls.
  uint64_t fn_taint[kShaderCodeWords] = {};
  const Walk* known = nullptr;
  Text fn[kShaderCodeWords];
  // The IF written last: its instruction, where its else part ends, and its three texts
  // (block(), "one IF for two").
  uint32_t if_pc = kNoJump, if_end = 0;
  Text if_cond, if_then, if_else;
  Walk(const ShaderMemory& memory, const VshConfig& config, uint32_t* in)
      : m(memory), v(config), inputs(in) {}
  uint64_t all_calls(uint32_t at, uint32_t num) const {
    if (known == nullptr) return 0;  // the first walk: this call's own set
    for (uint32_t k = 0; k < known->functions; ++k)
      if (known->fn_at[k] == at && known->fn_num[k] == num) return known->fn_taint[k];
    return ~uint64_t(0);  // not met by the first walk: every product wrapped
  }
  int fail(uint32_t pc) {
    stop = vsh_stop(pc, m.code[pc] >> 26);
    return kFail;
  }
};

// Walks block [start, end) into `t` (nullptr: checks only). `cont` is where the structure goes
// after the block's last instruction, `f` the stacks on entry and, on kOn, at the exit; `call`
// whether the block is part of a CALL's function. kEnded: every path through it ends at an END.
int block(Walk& w, Text* t, uint32_t start, uint32_t end, uint32_t cont, Flow& f, bool call) {
  for (uint32_t pc = start; pc < end;) {
    Ins i;
    if (++w.steps > kSteps || !decode(w.m, pc, &i) || !runnable(i)) return w.fail(pc);
    if (i.idx == 3 && f.loops == 0) return w.fail(pc);
    const uint32_t after = pc + 1 < end ? pc + 1 : cont;
    if (i.op == kEnd) {  // the vertex ends: only in main(), not in a function (it would return)
      if (call) return w.fail(pc);
      if (t) put(*t, "  pica_end();\n  return;\n");
      return kEnded;
    }
    if (i.op == kIfu || i.op == kIfc) {  // the body [pc + 1, DST), the else part [DST, DST + NUM)
      const uint32_t d = i.to, e = i.to + i.num, next = e < end ? e : cont;
      if (d <= pc + 1 || e > end) return w.fail(pc);
      Flow ft = f, ff = f;
      if (!push_if(ft, d, e) || next_pc(ft, pc, kNoJump) != pc + 1) return w.fail(pc);
      if (next_pc(ff, pc, d) != (i.num ? d : next)) return w.fail(pc);
      // The two parts are written apart and put together below.
      Text cond, then_text, else_text;
      if (t) condition(cond, i);
      const uint64_t before = w.taint;
      const int rt = block(w, t ? &then_text : nullptr, pc + 1, d, next, ft, call);
      if (rt == kFail) return kFail;
      const uint64_t taint_t = w.taint;
      w.taint = before;
      w.if_pc = kNoJump;
      const int rf = i.num ? block(w, t ? &else_text : nullptr, d, e, next, ff, call) : kOn;
      if (rf == kFail) return kFail;
      if (t) {
        // One IF for two: "if (a) X else { if (b) X else Y }", the else part nothing but that
        // second IF (and NOPs after it) and both X the same text, is written "if (a || b) X else
        // Y". The conditions only read (cmp, a bool uniform), so it runs the same instructions.
        // Written twice, the driver compiles X twice.
        bool alone = i.num != 0 && w.if_pc == d && w.if_end <= e;  // NOPs may follow it
        for (uint32_t k = w.if_end; alone && k < e; ++k) alone = w.m.code[k] >> 26 == kNop;
        if (alone && same(w.if_then, then_text)) {
          Text both;
          put(both, "(%s) || (%s)", cond.p, w.if_cond.p);
          copy(cond, both);
          copy(else_text, w.if_else);
        }
        put(*t, "  if (%s) {\n%s", cond.p, then_text.n ? then_text.p : "");
        if (else_text.n != 0) put(*t, "  } else {\n%s", else_text.p);
        put(*t, "  }\n");
        w.if_pc = pc, w.if_end = e;
        copy(w.if_cond, cond), copy(w.if_then, then_text), copy(w.if_else, else_text);
      }
      // What goes on after the IF: either part's, but not that of a part that ended the vertex.
      w.taint = (rt == kOn ? taint_t : 0) | (rf == kOn ? w.taint : 0);
      if (rt == kEnded && rf == kEnded) return kEnded;
      if (rt == kOn && rf == kOn && !same(ft, ff)) return w.fail(pc);
      f = rt == kOn ? ft : ff;
      pc = e;
      continue;
    }
    if (i.op == kLoop) {  // the body [pc + 1, DST + 1), inclusive of DST
      const uint32_t d = i.to;
      if (d <= pc || d >= end || d >= kShaderCodeWords || i.b >= 4) return w.fail(pc);
      const uint32_t x = w.v.ints[i.b][0], y = w.v.ints[i.b][1], z = w.v.ints[i.b][2];
      Flow fl = f;
      if (!push_loop(fl, d + 1, pc + 1, x, z) || next_pc(fl, pc, kNoJump) != pc + 1)
        return w.fail(pc);
      // On a repetition the LOOP's PC update wins over the target instruction's jump, so a CALL,
      // CALLU, CALLC, IFU or IFC at DST does not branch or return there every iteration (its
      // stack effect may still happen each time); stop at the LOOP when it has an earlier
      // repetition.
      if (x != 0) {
        Ins target;
        if (decode(w.m, d, &target) &&
            (target.op == kCall || target.op == kCallc || target.op == kCallu ||
             target.op == kIfu || target.op == kIfc))
          return w.fail(pc);
      }
      // The walk checks the final iteration, where the LOOP stack entry pops.
      Flow fb = fl;
      fb.loop_left[fb.loops - 1] = 0;
      const uint32_t next = d + 1 < end ? d + 1 : cont;
      // A value written in an earlier iteration may reach an instruction before it is written
      // again: every temporary may hold an infinity within the loop.
      w.taint = ~uint64_t(0);
      uint32_t name = 0;
      if (t) {
        name = w.loop_names++;
        put(*t, "  aL = %u;\n", y);
        put(*t, "  for (int pica_l%u = 0; pica_l%u <= %u; ++pica_l%u) {\n", name, name, x, name);
      }
      const int rb = block(w, t, pc + 1, d + 1, next, fb, call);
      if (rb == kFail) return kFail;
      // Every repetition starts with the IF and CALL stacks the first iteration had. A target
      // at an enclosing IF or CALL boundary pops that entry on the first repetition, so a later
      // iteration starts without it; the final-iteration walk above cannot express that flow.
      if (rb == kOn && x != 0 && !same_if_call(fb, fl)) return w.fail(pc);
      if (t) {
        if (rb == kOn) put(*t, "    aL += %u;\n", z);
        put(*t, "  }\n");
      }
      if (rb == kEnded) return kEnded;
      if (rb == kOn && x != 0) {
        // Walk one earlier repetition too: the final-iteration walk above cannot see a CALL or
        // IF whose continuation or jump is overridden by the repeat (a CALL whose function ends
        // at DST, for example). That repetition must reach the LOOP's body start with the same
        // IF and CALL stacks and only the top LOOP's count decremented.
        Walk* probe = new Walk(w.m, w.v, w.inputs);
        probe->steps = w.steps;
        Flow fn = fl;
        const int rn = block(*probe, nullptr, pc + 1, d + 1, pc + 1, fn, call);
        w.steps = probe->steps;
        delete probe;
        if (rn == kFail || (rn == kOn && !same_after_repeat(fn, fl))) return w.fail(pc);
      }
      if (d + 1 < end && !same(fb, f)) return w.fail(pc);
      f = fb;
      pc = d + 1;
      continue;
    }
    if (i.op == kCall || i.op == kCallc || i.op == kCallu) {
      // The function [DST, DST + NUM), made the first time it is called; CALLC/CALLU only call
      // it when their condition holds.
      const bool conditional = i.op != kCall;
      const uint32_t d = i.to, e = i.to + i.num;
      Flow fc = f;
      if (i.num == 0 || !push_call(fc, e, pc + 1) || next_pc(fc, pc, d) != d) return w.fail(pc);
      uint32_t k = 0;
      while (k < w.functions && (w.fn_at[k] != d || w.fn_num[k] != i.num)) ++k;
      Text* body = nullptr;
      if (k == w.functions) {
        w.fn_at[k] = d;
        w.fn_num[k] = i.num;
        body = &w.fn[w.functions++];
      }
      const uint64_t before = w.taint;
      w.fn_taint[k] |= w.taint;
      // The walk that writes the function's text starts from all its calls' sets (and so goes on
      // from what any of them may leave); every other walk from this call's own.
      if (body != nullptr) w.taint |= w.all_calls(d, i.num);
      if (block(w, body, d, e, after, fc, true) != kOn) return kFail;
      if (conditional) {
        if (!same(fc, f)) return w.fail(pc);
        w.taint |= before;  // the condition's false path leaves the state as it was
      }
      if (t) {
        if (!conditional) {
          put(*t, "  f%u_%u();\n", d, i.num);
        } else {
          Text cond;
          condition(cond, i);
          put(*t, "  if (%s) {\n    f%u_%u();\n  }\n", cond.p, d, i.num);
        }
      }
      f = fc;
      ++pc;
      continue;
    }
    if (t && i.op != kNop) statement(*t, i, w.inputs, w.taint);
    w.taint = taint_after(i, w.taint);
    if (next_pc(f, pc, kNoJump) != after) return w.fail(pc);
    ++pc;
  }
  return kOn;
}

}  // namespace

const char* vsh_opcode_name(uint32_t opcode) { return opcode < 64 ? kOpNames[opcode] : nullptr; }

// GPUREG_SH_ENTRYPOINT (0x2BA) bits 0-15 "Code entry point offset, in 32-bit words", 16-31
// "0x7FFF"; GPUREG_SH_BOOLUNIFORM (0x2B0) bits 0-15 b0-b15, 16-31 "0x7FFF"; GPUREG_SH_OUTMAP_TOTAL
// (0x04F) bits 0-2 "Number of following attributes"; GPUREG_SH_OUTMAP_Oi (0x050-0x056) bits 0-4,
// 8-12, 16-20, 24-28 the semantic of the register's x, y, z, w; GPUREG_VSH_OUTMAP_MASK (0x2BD)
// bit i "Output register oi enabled" (3dbrew). Output k is the k-th enabled register (gbatek:
// the map registers "map components of the corresponding vertex shader output register (o0..o6)").
// Semantics: 0x00-0x03 position x-w, 0x04-0x07 normquat, 0x08-0x0B colour, 0x0C-0x0D texcoord0
// u, v, 0x0E-0x0F texcoord1, 0x10 texcoord0 w, 0x12-0x14 view, 0x16-0x17 texcoord2, 0x1F "Unused
// component" (gbatek, 3dbrew). What stops: a value the pages do not give in the reserved bits, an
// entry point past the code, a count other
// than the enabled registers, a register past o6 enabled, a semantic not listed or named twice,
// a position component not mapped.
uint32_t vsh_config(const Gpu& g, VshConfig* v) {
  memset(v, 0, sizeof *v);
  const uint32_t entry = g.reg(0x2BA), bools = g.reg(0x2B0), mask = g.reg(0x2BD);
  if (entry >> 16 != 0x7FFF || (entry & 0xFFFF) >= kShaderCodeWords) return 0x2BA;
  if (bools >> 16 != 0x7FFF) return 0x2B0;
  v->entry = entry & 0xFFFF;
  v->bools = bools & 0xFFFF;
  v->outputs = g.reg(0x04F);
  if (v->outputs == 0 || v->outputs > kShaderOutputs) return 0x04F;
  if ((mask & ~0x7Fu) != 0 || uint32_t(__builtin_popcount(mask)) != v->outputs) return 0x2BD;
  uint32_t seen = 0, k = 0;
  for (uint32_t o = 0; o < kShaderOutputs; ++o)
    if (mask >> o & 1) v->out_reg[k++] = uint8_t(o);
  for (k = 0; k < v->outputs; ++k) {
    const uint32_t map = g.reg(0x050 + k);
    if ((map & 0xE0E0E0E0) != 0) return 0x050 + k;
    for (uint32_t c = 0; c < 4; ++c) {
      const uint32_t sem = map >> (8 * c) & 0x1F;
      if (sem == 0x1F) continue;
      if (sem == 0x11 || sem == 0x15 || sem > 0x17 || (seen >> sem & 1)) return 0x050 + k;
      seen |= 1u << sem;
      if (sem < 4) v->position[sem] = uint8_t(4 * k + c);
      if (sem >= 8 && sem < 12) v->colour[sem - 8] = uint8_t(4 * k + c);
      if (sem >= 0x0C && sem < 0x10) v->texcoord[(sem - 0x0C) / 2][sem & 1] = uint8_t(4 * k + c);
      if (sem == 0x16 || sem == 0x17) v->texcoord[2][sem & 1] = uint8_t(4 * k + c);
      if (sem >= 4 && sem < 8) v->normquat[sem - 4] = uint8_t(4 * k + c);
      if (sem >= 0x12 && sem < 0x15) v->view[sem - 0x12] = uint8_t(4 * k + c);
    }
  }
  if ((seen & 0xF) != 0xF) return 0x050;
  v->semantics = seen;
  memcpy(v->c, g.vsh_floats(), sizeof v->c);  // decoded once per uniform write
  for (uint32_t k = 0; k < 4; ++k) {
    const uint32_t r = g.reg(0x2B1 + k);
    for (uint32_t c = 0; c < 4; ++c) v->ints[k][c] = uint8_t(r >> (8 * c));
  }
  return kNumRegs;
}

// The translation: main() is the block from the entry point to its END (walked by block()), each
// instruction a statement over the registers as GLSL variables, each IF an if/else, each CALL a
// function, each LOOP a for over its INT.x+1 iterations with aL from INT.y stepped by INT.z; the
// END writes the outputs (pica_end()) and returns. The registers and aL start as zeros, the
// comparison results as false.
uint32_t vsh_glsl(const Gpu& g, const VshConfig& v, char** source, uint32_t* inputs) {
  *source = nullptr;
  *inputs = 0;
  // The first walk only finds each function's calls (Walk::fn_taint); its text is dropped.
  Walk* first = new Walk(g.vsh(), v, inputs);
  Text body;
  Flow f = {};
  int r = block(*first, &body, v.entry, kShaderCodeWords, kShaderCodeWords, f, false);
  Walk* w = first;
  if (r == kEnded) {
    w = new Walk(g.vsh(), v, inputs);
    w->known = first;
    body.n = 0;
    f = {};
    *inputs = 0;
    r = block(*w, &body, v.entry, kShaderCodeWords, kShaderCodeWords, f, false);
  }
  const uint32_t stop = r == kEnded ? kNumRegs : r == kOn ? vsh_stop(kShaderCodeWords, 0) : w->stop;
  if (w != first) delete first;
  if (stop != kNumRegs) {
    delete w;
    return stop;
  }
  Text t;
  // GLSL ES 3.10, linked as a separate program; Mesa did not validate a pipeline of two
  // separate 3.00 programs.
  put(t,
      "#version 310 es\n"
      "// The PICA200 vertex shader, translated by runtime/pica/vsh.cpp.\n"
      "precision highp float;\n"
      "precision highp int;\n"
      "uniform vec4 c[96];\n"
      "uniform int pica_b;\n"
      "uniform vec2 pica_depth;\n");
  for (uint32_t n = 0; n < 16; ++n)
    if (*inputs >> n & 1) put(t, "layout(location = %u) in vec4 v%u;\n", n, n);
  for (uint32_t k = 0; k < v.outputs; ++k) put(t, "out vec4 pica_o%u;\n", k);
  // r0-r15 and o0-o15 are variables of their own, not two arrays: an index is always a constant,
  // and the Mali-G52's driver takes about 10 % less to make a pipeline of them (#297, 8 programs
  // on the RG DS, 2026-12-23).
  for (uint32_t n = 0; n < 16; ++n) put(t, "vec4 r%u, o%u;\n", n, n);
  put(t,
      "ivec2 a0;\n"
      "int aL;\n"
      "bvec2 cmp;\n"
      "vec4 crel(int i, int a) {\n"
      "  int k = (i + (a < -128 || a > 127 ? 0 : a)) & 127;\n"
      "  return k > 95 ? vec4(1.0) : c[k];\n"
      "}\n"
      "vec4 vmax(vec4 a, vec4 b) { return mix(b, a, greaterThan(a, b)); }\n"
      "vec4 vmin(vec4 a, vec4 b) { return mix(b, a, lessThan(a, b)); }\n"
      "int mova(float f) { return isnan(f) ? 0 : int(clamp(trunc(f), -32768.0, 32767.0)); }\n"
      "vec4 pmul(vec4 a, vec4 b) {\n"
      "  vec4 z = vec4(equal(a, vec4(0.0))) * vec4(isinf(b)) +\n"
      "           vec4(equal(b, vec4(0.0))) * vec4(isinf(a));\n"
      "  return mix(a * b, vec4(0.0), greaterThan(z, vec4(0.0)));\n"
      "}\n"
      "float pdot3(vec4 a, vec4 b) { vec4 m = pmul(a, b); return m.x + m.y + m.z; }\n"
      "float pdot4(vec4 a, vec4 b) { vec4 m = pmul(a, b); return m.x + m.y + m.z + m.w; }\n"
      // The same products where `f` is finite (statement(): not among the components that may
      // hold an infinity), so only 0 in f times an infinity in x is looked for.
      "vec4 pmulf(vec4 f, vec4 x) {\n"
      "  vec4 z = vec4(equal(f, vec4(0.0))) * vec4(isinf(x));\n"
      "  return mix(f * x, vec4(0.0), greaterThan(z, vec4(0.0)));\n"
      "}\n"
      "float pdot3f(vec4 f, vec4 x) { vec4 m = pmulf(f, x); return m.x + m.y + m.z; }\n"
      "float pdot4f(vec4 f, vec4 x) { vec4 m = pmulf(f, x); return m.x + m.y + m.z + m.w; }\n"
      // RCP and RSQ of 0 and of -0 are +inf: 3dbrew GPU/Shader Instruction Set,
      // "Floating-Point Behavior": "rcp(-0)" "+inf" "no -0 so differs from IEEE where rcp(-0) =
      // -inf", "rcp(0)" "+inf", "rsq(-0)" "+inf" (the same note). IEEE's 1 / x gives -inf for -0,
      // and GLSL leaves inversesqrt(x) undefined for x <= 0, so 0 (== -0) is answered here.
      // ASSUMPTION: rsq(+0) is +inf (IEEE's; the page lists rsq(-0) only); flips if the hardware
      // gives anything else for it.
      "float prcp(float x) { return x == 0.0 ? uintBitsToFloat(0x7F800000u) : 1.0 / x; }\n"
      "float prsq(float x) { return x == 0.0 ? uintBitsToFloat(0x7F800000u) : inversesqrt(x); }\n");
  for (uint32_t k = 0; k < w->functions; ++k)
    put(t, "void f%u_%u();\n", w->fn_at[k], w->fn_num[k]);
  put(t, "void pica_end() {\n");
  for (uint32_t k = 0; k < v.outputs; ++k) put(t, "  pica_o%u = o%u;\n", k, v.out_reg[k]);
  // The depth map (GPUREG_DEPTHMAP_*, 3dbrew): depth = scale * z / w + offset, where the PICA
  // keeps -w <= z <= 0 ("Z should be -1.0..+0.0 to pass near/far clipping", gbatek). GL's depth
  // is (z' / w + 1) / 2 with -w <= z' <= w, so z' = 2 * scale * z + (2 * offset - 1) * w gives
  // GL the same depth, clipped where it leaves 0..1.
  put(t, "  vec4 p = vec4(");
  for (uint32_t c = 0; c < 4; ++c)
    put(t, "%spica_o%u.%c", c ? ", " : "", v.position[c] / 4, kXyzw[v.position[c] % 4]);
  put(t,
      ");\n"
      "  gl_Position = vec4(p.xy, 2.0 * pica_depth.x * p.z + (2.0 * pica_depth.y - 1.0) * p.w,"
      " p.w);\n"
      "}\n"
      "void main() {\n");
  for (uint32_t n = 0; n < 16; ++n) put(t, "  r%u = vec4(0.0);\n  o%u = vec4(0.0);\n", n, n);
  put(t,
      "  a0 = ivec2(0);\n"
      "  aL = 0;\n"
      "  cmp = bvec2(false);\n"
      "%s"
      "}\n",
      body.p ? body.p : "");
  for (uint32_t k = 0; k < w->functions; ++k)
    put(t, "void f%u_%u() {\n%s}\n", w->fn_at[k], w->fn_num[k], w->fn[k].p ? w->fn[k].p : "");
  delete w;
  *source = t.p;
  t.p = nullptr;
  return kNumRegs;
}

// The interpreter follows the page's control flow as it is written (next_pc), with no structure.
uint32_t vsh_run(const Gpu& g, const VshConfig& v, const float in[16][4], float out[16][4]) {
  State st;
  memset(&st, 0, sizeof st);
  Flow f = {};
  uint32_t steps = 0;
  for (uint32_t pc = v.entry;;) {
    if (pc >= kShaderCodeWords) return vsh_stop(kShaderCodeWords, 0);
    const uint32_t stop = vsh_stop(pc, g.vsh().code[pc] >> 26);
    Ins i;
    if (++steps > kSteps || !decode(g.vsh(), pc, &i) || !runnable(i)) return stop;
    if (i.idx == 3 && f.loops == 0) return stop;
    uint32_t jump = kNoJump;
    if (i.op == kEnd) break;
    if (i.op == kIfu || i.op == kIfc) {
      if (!holds(st, v, i))
        jump = i.to;
      else if (!push_if(f, i.to, i.to + i.num))
        return stop;
    } else if (i.op == kCall) {
      if (!push_call(f, i.to + i.num, pc + 1)) return stop;
      jump = i.to;
    } else if (i.op == kCallc || i.op == kCallu) {
      if (holds(st, v, i)) {
        if (!push_call(f, i.to + i.num, pc + 1)) return stop;
        jump = i.to;
      }
    } else if (i.op == kLoop) {
      const uint32_t d = i.to;
      if (d <= pc || d >= kShaderCodeWords || i.b >= 4) return stop;
      if (!push_loop(f, d + 1, pc + 1, v.ints[i.b][0], v.ints[i.b][2])) return stop;
      st.aL = int32_t(v.ints[i.b][1]);
    } else if (i.op != kNop) {
      execute(st, v, in, i);
    }
    pc = next_pc(f, pc, jump, &st.aL);
    if (pc == kNoJump) return stop;
  }
  memcpy(out, st.o, sizeof st.o);
  return kNumRegs;
}

}  // namespace pica
