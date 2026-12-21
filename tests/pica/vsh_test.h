// Vertex shader programs written by hand for the tests: instruction and
// operand descriptor encoders as 3dbrew GPU/Shader Instruction Set
// (https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set) lays them out, the integer uniform
// registers as 3dbrew GPU/Internal Registers (https://www.3dbrew.org/wiki/GPU/Internal_Registers)
// lays them out, and the command lists that upload a program, its uniforms and its configuration
// to a pica::Gpu.
#pragma once

#include "pica_test.h"
#include "vsh.h"

namespace vt {

// Sources: v0-v15, r0-r15, c0-c95 as their raw values; destinations o0-o15, r0-r15.
constexpr uint32_t v(uint32_t n) { return n; }
constexpr uint32_t r(uint32_t n) { return 0x10 + n; }
constexpr uint32_t c(uint32_t n) { return 0x20 + n; }
constexpr uint32_t o(uint32_t n) { return n; }

// Component selectors: component 0's source in bits 6-7, ... 3's in 0-1 (0 x, 1 y, 2 z, 3 w).
constexpr uint32_t sel(uint32_t a, uint32_t b, uint32_t cc, uint32_t d) {
  return a << 6 | b << 4 | cc << 2 | d;
}
constexpr uint32_t kXyzw = sel(0, 1, 2, 3);
// Destination masks: bit 3 x, 2 y, 1 z, 0 w.
constexpr uint32_t kAll = 0xF, kX = 0x8, kY = 0x4, kZ = 0x2, kW = 0x1;

// An operand descriptor: the mask, then each source's selector and negation.
constexpr uint32_t desc(uint32_t mask, uint32_t s1 = kXyzw, bool n1 = false,
                        uint32_t s2 = kXyzw, bool n2 = false, uint32_t s3 = kXyzw,
                        bool n3 = false) {
  return mask | uint32_t(n1) << 4 | s1 << 5 | uint32_t(n2) << 13 | s2 << 14 | uint32_t(n3) << 22 |
         s3 << 23;
}

// Format 1 and 1u: descriptor id 0-127, SRC2 (5 bits), SRC1 (7 bits), IDX_1, DST, opcode.
constexpr uint32_t f1(uint32_t op, uint32_t dst, uint32_t src1, uint32_t src2, uint32_t d,
                      uint32_t idx = 0) {
  return op << 26 | dst << 21 | idx << 19 | src1 << 12 | src2 << 7 | d;
}
// Format 5, MAD: descriptor id 0-31, SRC3 (5 bits), SRC2 (7 bits), SRC1 (5 bits), IDX_2, DST.
constexpr uint32_t mad(uint32_t dst, uint32_t src1, uint32_t src2, uint32_t src3, uint32_t d,
                       uint32_t idx = 0) {
  return 0x38u << 26 | dst << 24 | idx << 22 | src1 << 17 | src2 << 10 | src3 << 5 | d;
}
constexpr uint32_t kAdd = 0x00, kDp3 = 0x01, kDp4 = 0x02, kMul = 0x08, kMax = 0x0C,
                   kMin = 0x0D, kRcp = 0x0E, kRsq = 0x0F, kMova = 0x12, kMov = 0x13;
constexpr uint32_t kNop = 0x21u << 26, kEnd = 0x22u << 26;
// Format 1c, CMP: CMPX, CMPY (0 EQ, 1 NE, 2 LT, 3 LE, 4 GT, 5 GE), then as format 1.
constexpr uint32_t cmp(uint32_t x, uint32_t y, uint32_t src1, uint32_t src2, uint32_t d,
                       uint32_t idx = 0) {
  return 0x2Eu << 26 | x << 24 | y << 21 | idx << 19 | src1 << 12 | src2 << 7 | d;
}
// Formats 2 and 3: CALL, CALLC, CALLU, IFU (bool b), IFC (CONDOP 0 OR, 1 AND, 2 X, 3 Y; REFX,
// REFY), LOOP (int register i); DST, NUM.
constexpr uint32_t call(uint32_t dst, uint32_t num) { return 0x24u << 26 | dst << 10 | num; }
constexpr uint32_t callc(uint32_t condop, uint32_t refx, uint32_t refy, uint32_t dst,
                         uint32_t num) {
  return 0x25u << 26 | refx << 25 | refy << 24 | condop << 22 | dst << 10 | num;
}
constexpr uint32_t callu(uint32_t b, uint32_t dst, uint32_t num) {
  return 0x26u << 26 | b << 22 | dst << 10 | num;
}
constexpr uint32_t ifu(uint32_t b, uint32_t dst, uint32_t num) {
  return 0x27u << 26 | b << 22 | dst << 10 | num;
}
constexpr uint32_t ifc(uint32_t condop, uint32_t refx, uint32_t refy, uint32_t dst, uint32_t num) {
  return 0x28u << 26 | refx << 25 | refy << 24 | condop << 22 | dst << 10 | num;
}
constexpr uint32_t loop(uint32_t i, uint32_t dst) {
  return 0x29u << 26 | i << 22 | dst << 10;
}

inline void put(pica::Gpu& g, uint32_t id, uint32_t value) {
  const uint32_t w[] = {value, hdr(id, 0xF, 0, false)};
  g.submit(w, 2);
}

// The program: `n` code words from offset 0, `m` descriptors from 0.
inline void load(pica::Gpu& g, const uint32_t* code, uint32_t n, const uint32_t* d, uint32_t m) {
  put(g, 0x2CB, 0);
  for (uint32_t i = 0; i < n; ++i) put(g, 0x2CC, code[i]);
  put(g, 0x2D5, 0);
  for (uint32_t i = 0; i < m; ++i) put(g, 0x2D6, d[i]);
}

// Float uniform c`i` in float32 mode: four words W, Z, Y, X.
inline void uniform(pica::Gpu& g, uint32_t i, float x, float y, float z, float w) {
  const float f[4] = {w, z, y, x};
  put(g, 0x2C0, 0x80000000u | i);
  for (float a : f) {
    uint32_t bits;
    memcpy(&bits, &a, 4);
    put(g, 0x2C1, bits);
  }
}

// Integer uniform i`i`: X, Y, Z and W in bits 0-7, 8-15, 16-23 and 24-31.
inline void int_uniform(pica::Gpu& g, uint32_t i, uint32_t x, uint32_t y, uint32_t z,
                        uint32_t w = 0) {
  put(g, 0x2B1 + i, (x & 0xFF) | (y & 0xFF) << 8 | (z & 0xFF) << 16 | (w & 0xFF) << 24);
}

// The configuration: entry point, bools, o0-o(n-1) enabled with the output map `map`.
inline void config(pica::Gpu& g, uint32_t entry, uint32_t bools, uint32_t n,
                   const uint32_t* map) {
  put(g, 0x2BA, 0x7FFF0000 | entry);
  put(g, 0x2B0, 0x7FFF0000 | bools);
  put(g, 0x04F, n);
  put(g, 0x2BD, (1u << n) - 1);
  for (uint32_t k = 0; k < n; ++k) put(g, 0x050 + k, map[k]);
}

// The usual map: o0 the position x, y, z, w, then colour, texcoord0 u, v, w, ... unused.
constexpr uint32_t kMap[7] = {0x03020100, 0x0B0A0908, 0x1F100D0C, 0x1F1F0F0E,
                              0x1F1F1716, 0x07060504, 0x1F141312};

// The STOP line of a vsh_stop() id.
inline bool vsh_line_is(uint32_t id, const char* want) {
  pica::Status s;
  s.stop = pica::Stop::kVertexShader;
  s.id = id;
  return line_is(s, want);
}

}  // namespace vt
