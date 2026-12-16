// The vertex shader's state: code, operand descriptors and float uniforms uploaded through
// their transfer registers are kept in pica::Gpu::vsh(), as 3dbrew GPU/Internal Registers,
// "Shader registers" describes them; CODETRANSFER_END is stored; what no page settles stops by
// name. Every list here is written by hand.
#include "pica_test.h"

// 64-bit FNV-1a over the words' little-endian bytes, written again here for the hash check.
static uint64_t fnv(uint64_t h, const uint32_t* w, uint32_t n) {
  for (uint32_t i = 0; i < n; ++i)
    for (uint32_t b = 0; b < 4; ++b) h = (h ^ ((w[i] >> (8 * b)) & 0xFF)) * 0x100000001B3u;
  return h;
}

int main() {
  // Code: the index, then words through DATA0 and, in one consecutive command, DATA1-DATA3; the
  // offset goes up by one per word. CODETRANSFER_END (value 1, 0, mask 0) and the command after
  // it are processed.
  pica::Gpu g;
  g.begin_frame(3);
  const uint32_t code[] = {5, hdr(0x2CB, 0xF, 0, false), 0xC0DE0005, hdr(0x2CC, 0xF, 1, false),
                           0xC0DE0006, 0,
                           0xC0DE0007, hdr(0x2CD, 0xF, 2, true), 0xC0DE0008, 0xC0DE0009,
                           1, hdr(0x2BF, 0xF, 0, false), 0, hdr(0x2BF, 0xF, 0, false),
                           7, hdr(0x2BF, 0x0, 0, false), 0x44, hdr(0x041, 0xF, 0, false)};
  CHECK(g.submit(code, sizeof code / 4).stop == pica::Stop::kNone && line_is(g.status(), ""));
  CHECK(g.vsh().code[4] == 0 && g.vsh().code[5] == 0xC0DE0005 && g.vsh().code[6] == 0xC0DE0006);
  CHECK(g.vsh().code[7] == 0xC0DE0007 && g.vsh().code[9] == 0xC0DE0009 && g.vsh().code[10] == 0);
  CHECK(g.reg(0x041) == 0x44 && g.reg(0x2BF) == 0);

  // Operand descriptors, the same way; then a new index rewrites from there.
  const uint32_t ops[] = {0, hdr(0x2D5, 0xF, 0, false), 0x0D0, hdr(0x2D6, 0xF, 1, false), 0x0D1, 0,
                          1, hdr(0x2D5, 0xF, 0, false), 0x1D1, hdr(0x2DD, 0xF, 0, false)};
  CHECK(g.submit(ops, sizeof ops / 4).stop == pica::Stop::kNone);
  CHECK(g.vsh().opdesc[0] == 0x0D0 && g.vsh().opdesc[1] == 0x1D1 && g.vsh().opdesc[2] == 0);

  // Float uniforms. float32 (bit 31): four words W, Z, Y, X per uniform, then the next uniform.
  const uint32_t f32[] = {0x80000005, hdr(0x2C0, 0xF, 4, true), 0x40800000, 0x40400000,
                          0x40000000, 0x3F800000,
                          0xA4,       hdr(0x2C1, 0xF, 3, false), 0xA3, 0xA2, 0xA1, 0};
  CHECK(g.submit(f32, sizeof f32 / 4).stop == pica::Stop::kNone);
  const pica::FloatUniform& c5 = g.vsh().f[5];
  CHECK(c5.x == 0x3F800000 && c5.y == 0x40000000 && c5.z == 0x40400000 && c5.w == 0x40800000);
  CHECK(c5.f32 && g.vsh().f[6].x == 0xA1 && g.vsh().f[6].w == 0xA4 && g.vsh().f[6].f32);
  // float24 (bit 31 clear): three words laid out as FIXEDATTRIB_DATA's: W << 8 |
  // Z's top byte, Z's low 16 bits << 16 | Y's top 16, Y's low byte << 24 | X.
  const uint32_t f24[] = {7, hdr(0x2C0, 0xF, 3, true), 0xD1D2D3C1, 0xC2C3B1B2, 0xB3A1A2A3, 0};
  CHECK(g.submit(f24, sizeof f24 / 4).stop == pica::Stop::kNone);
  const pica::FloatUniform& c7 = g.vsh().f[7];
  CHECK(c7.x == 0xA1A2A3 && c7.y == 0xB1B2B3 && c7.z == 0xC1C2C3 && c7.w == 0xD1D2D3 && !c7.f32);
  // Float24 words for (0, 1, 2, 3), and the same decode as FIXEDATTRIB_DATA's for one set of
  // words.
  const uint32_t nums[] = {9, hdr(0x2C0, 0xF, 3, true), 0x40800040, 0x00003F00, 0x00000000, 0,
                           3, hdr(0x232, 0xF, 0, false), 0x40800040, hdr(0x233, 0xF, 2, true),
                           0x00003F00, 0x00000000};
  CHECK(g.submit(nums, sizeof nums / 4).stop == pica::Stop::kNone);
  const pica::FloatUniform& c9 = g.vsh().f[9];
  CHECK(pica::f24(c9.x) == 0.0f && pica::f24(c9.y) == 1.0f && pica::f24(c9.z) == 2.0f);
  CHECK(pica::f24(c9.w) == 3.0f && !c9.f32);
  uint32_t fixed[4];
  CHECK(g.fixed_attribute(3, fixed) && fixed[0] == c9.x && fixed[1] == c9.y && fixed[2] == c9.z &&
        fixed[3] == c9.w);
  CHECK(g.vsh().f[8].x == 0 && !g.vsh().f[8].f32);
  // An incomplete uniform is not set: two of three words leave c8 as it was.
  const uint32_t part[] = {8, hdr(0x2C0, 0xF, 2, true), 0x11, 0x22};
  CHECK(g.submit(part, 4).stop == pica::Stop::kNone && g.vsh().f[8].x == 0);
  // ... and a new index while it is incomplete stops, naming the index register.
  const uint32_t again[] = {9, hdr(0x2C0, 0xF, 0, false)};
  CHECK(line_is(g.submit(again, 2), "pica: STOP VSH_FLOATUNIFORM_INDEX (0x2C0) frame 3"));

  // The configuration registers of the vertex shader are stored as written, no stop.
  pica::Gpu k;
  const uint32_t cfg[] = {0x7FFF0262, hdr(0x2B0, 0xF, 4, true), 0x01020304, 0x05060708, 0x090A0B0C,
                          0x0D0E0F10, 0xA0000007, hdr(0x2B9, 0xF, 4, true), 0x7FFF0000,
                          0x76543210, 0xFEDCBA98, 0x7F, 7, hdr(0x242, 0xF, 0, false)};
  CHECK(k.submit(cfg, sizeof cfg / 4).stop == pica::Stop::kNone);
  CHECK(k.reg(0x2B0) == 0x7FFF0262 && k.reg(0x2B4) == 0x0D0E0F10 && k.reg(0x2B9) == 0xA0000007);
  CHECK(k.reg(0x2BA) == 0x7FFF0000 && k.reg(0x2BC) == 0xFEDCBA98 && k.reg(0x2BD) == 0x7F);
  CHECK(k.reg(0x242) == 7);

  // What no page settles stops, naming the id; the value is stored first.
  struct Case {
    uint32_t first[2], then[2];
    const char* line;
  };
  const Case stops[] = {
      // a DATA write before its INDEX register was ever written
      {{0, hdr(0x041, 0xF, 0, false)}, {1, hdr(0x2CC, 0xF, 0, false)},
       "pica: STOP VSH_CODETRANSFER_DATA0 (0x2CC) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {1, hdr(0x2DD, 0xF, 0, false)},
       "pica: STOP VSH_OPDESCS_DATA7 (0x2DD) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {1, hdr(0x2C8, 0xF, 0, false)},
       "pica: STOP VSH_FLOATUNIFORM_DATA7 (0x2C8) frame 0"},
      // a mask other than 0xF, on an INDEX and on a DATA register
      {{0, hdr(0x041, 0xF, 0, false)}, {0, hdr(0x2CB, 0x7, 0, false)},
       "pica: STOP VSH_CODETRANSFER_INDEX (0x2CB) frame 0"},
      {{0, hdr(0x2D5, 0xF, 0, false)}, {1, hdr(0x2D6, 0xE, 0, false)},
       "pica: STOP VSH_OPDESCS_DATA0 (0x2D6) frame 0"},
      // set bits outside an INDEX register's fields
      {{0, hdr(0x041, 0xF, 0, false)}, {0x1000, hdr(0x2CB, 0xF, 0, false)},
       "pica: STOP VSH_CODETRANSFER_INDEX (0x2CB) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {0x1000, hdr(0x2D5, 0xF, 0, false)},
       "pica: STOP VSH_OPDESCS_INDEX (0x2D5) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {0x80000100, hdr(0x2C0, 0xF, 0, false)},
       "pica: STOP VSH_FLOATUNIFORM_INDEX (0x2C0) frame 0"},
      // past the end of code memory, descriptor memory, c95
      {{512, hdr(0x2CB, 0xF, 0, false)}, {1, hdr(0x2CC, 0xF, 0, false)},
       "pica: STOP VSH_CODETRANSFER_DATA0 (0x2CC) frame 0"},
      {{128, hdr(0x2D5, 0xF, 0, false)}, {1, hdr(0x2D6, 0xF, 0, false)},
       "pica: STOP VSH_OPDESCS_DATA0 (0x2D6) frame 0"},
      {{0x80000060, hdr(0x2C0, 0xF, 0, false)}, {1, hdr(0x2C1, 0xF, 0, false)},
       "pica: STOP VSH_FLOATUNIFORM_DATA0 (0x2C1) frame 0"},
      // a geometry-shader mode
      {{0, hdr(0x041, 0xF, 0, false)}, {2, hdr(0x229, 0x1, 0, false)},
       "pica: STOP GEOSTAGE_CONFIG (0x229) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {1, hdr(0x244, 0xF, 0, false)},
       "pica: STOP VSH_COM_MODE (0x244) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {0x08000007, hdr(0x2B9, 0xB, 0, false)},
       "pica: STOP VSH_INPUTBUFFER_CONFIG (0x2B9) frame 0"},
      {{0, hdr(0x041, 0xF, 0, false)}, {0xA0000107, hdr(0x2B9, 0xF, 0, false)},
       "pica: STOP VSH_INPUTBUFFER_CONFIG (0x2B9) frame 0"},
  };
  for (const Case& c : stops) {
    pica::Gpu s;
    const uint32_t w[] = {c.first[0], c.first[1], c.then[0],
                          c.then[1],  5,          hdr(0x042, 0xF, 0, false)};
    CHECK(line_is(s.submit(w, 6), c.line));
    CHECK((c.then[1] >> 16 & 0xF) != 0xF || s.reg(c.then[1] & 0xFFFF) == c.then[0]);
    CHECK(s.reg(0x042) == 0);
  }
  // The last words that fit go in: code 511, descriptor 127, c95.
  pica::Gpu e;
  const uint32_t last[] = {511, hdr(0x2CB, 0xF, 0, false), 0xE1, hdr(0x2CC, 0xF, 0, false),
                           127, hdr(0x2D5, 0xF, 0, false), 0xE2, hdr(0x2D6, 0xF, 0, false),
                           0x8000005F, hdr(0x2C0, 0xF, 4, true), 4, 3, 2, 1};
  CHECK(e.submit(last, sizeof last / 4).stop == pica::Stop::kNone);
  CHECK(e.vsh().code[511] == 0xE1 && e.vsh().opdesc[127] == 0xE2 && e.vsh().f[95].x == 1);
  // The same modes without the byte that selects them, or with the vertex-shader values, go on.
  const uint32_t modes[] = {0x102, hdr(0x229, 0x2, 0, false), 0x100, hdr(0x229, 0xF, 0, false),
                            0x1, hdr(0x244, 0x2, 0, false), 0, hdr(0x244, 0xF, 0, false),
                            0x0800FF07, hdr(0x2B9, 0x5, 0, false),
                            0xA0000007, hdr(0x2B9, 0xF, 0, false)};
  CHECK(e.submit(modes, sizeof modes / 4).stop == pica::Stop::kNone);

  // The program hash: 64-bit FNV-1a over code, then descriptors. Equal for equal memory, changed
  // by one code word or one descriptor, not by a uniform.
  pica::Gpu a, b;
  uint64_t zero = fnv(0xCBF29CE484222325u, a.vsh().code, pica::kShaderCodeWords);
  zero = fnv(zero, a.vsh().opdesc, pica::kShaderOpdescs);
  CHECK(a.vsh_program_hash() == zero && b.vsh_program_hash() == zero);
  const uint32_t up[] = {0, hdr(0x2CB, 0xF, 0, false), 0x12345678, hdr(0x2CC, 0xF, 0, false),
                         0, hdr(0x2D5, 0xF, 0, false), 0x9ABC, hdr(0x2D6, 0xF, 0, false)};
  CHECK(a.submit(up, 8).stop == pica::Stop::kNone && b.submit(up, 8).stop == pica::Stop::kNone);
  const uint64_t ha = a.vsh_program_hash();
  CHECK(ha == b.vsh_program_hash() && ha != zero);
  CHECK(ha == fnv(fnv(0xCBF29CE484222325u, a.vsh().code, 512), a.vsh().opdesc, 128));
  const uint32_t uni[] = {0x80000000, hdr(0x2C0, 0xF, 4, true), 1, 2, 3, 4};
  CHECK(b.submit(uni, 6).stop == pica::Stop::kNone && b.vsh_program_hash() == ha);
  const uint32_t op2[] = {0, hdr(0x2D5, 0xF, 0, false), 0x9ABD, hdr(0x2D6, 0xF, 0, false)};
  CHECK(b.submit(op2, 4).stop == pica::Stop::kNone && b.vsh_program_hash() != ha);
  const uint32_t code2[] = {0, hdr(0x2CB, 0xF, 0, false), 0x12345679, hdr(0x2CC, 0xF, 0, false)};
  CHECK(a.submit(code2, 4).stop == pica::Stop::kNone && a.vsh_program_hash() != ha);
  return pass("vsh");
}
