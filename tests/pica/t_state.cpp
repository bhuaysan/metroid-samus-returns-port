// The processor's part of a savestate (pica.h Gpu::save_state, load_state) on register writes we
// made up: a processor loaded from another's bytes
// holds its register file, written masks, shader memory, float uniforms, fixed attributes and fog
// table, and goes on from its transfer cursors as the saved one does - a uniform and a fixed
// attribute caught between their words, the next shader word, the next fog entry. A stopped
// processor's bytes, bytes of another size and a partial word count no list leaves are refused
// and change nothing.
#include <vector>

#include "pica_test.h"

namespace {

void set(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

std::vector<uint8_t> bytes(const pica::Gpu& g) {
  std::vector<uint8_t> b(pica::Gpu::state_bytes());
  g.save_state(b.data());
  return b;
}

// Everything a reader of the processor can see is the same in both.
bool same(const pica::Gpu& a, const pica::Gpu& b) {
  for (uint32_t id = 0; id < pica::kNumRegs; ++id)
    if (a.reg(id) != b.reg(id) || a.written(id) != b.written(id)) return false;
  if (memcmp(&a.vsh(), &b.vsh(), sizeof(pica::ShaderMemory)) != 0) return false;
  if (memcmp(a.vsh_floats(), b.vsh_floats(), sizeof(float) * 4 * pica::kFloatUniforms) != 0) return false;
  if (a.vsh_program_hash() != b.vsh_program_hash()) return false;
  for (uint32_t i = 0; i < 12; ++i) {
    uint32_t x[4] = {}, y[4] = {};
    if (a.fixed_attribute(i, x) != b.fixed_attribute(i, y) || memcmp(x, y, sizeof x) != 0) return false;
  }
  return memcmp(a.fog_table(), b.fog_table(), 4 * pica::kFogEntries) == 0 &&
         a.fog_table_complete() == b.fog_table_complete() && a.status().stop == b.status().stop;
}

// What both are given after the load: the rest of the partial writes, and one more of each.
void rest(pica::Gpu& g) {
  set(g, 0x2C1, 0x3F800000);   // the uniform's last two words (float32 mode)
  set(g, 0x2C1, 0x40000000);
  set(g, 0x234, 0x00400000);   // the fixed attribute's last word
  set(g, 0x2CC, 0x88000000);   // shader code word 3
  set(g, 0x0E8, 0x00001234);   // fog entry 3
  set(g, 0x101, 0x01020304, 0x5);
}

}  // namespace

int main() {
  pica::Gpu a;
  set(a, 0x0C0, 0x0EE00EE0);
  set(a, 0x101, 0xAABBCCDD, 0x3);
  set(a, 0x2CB, 0);            // shader code from word 0
  set(a, 0x2CC, 0x4C000000);
  set(a, 0x2CC, 0x4C201000);
  set(a, 0x2CC, 0x4C202000);
  set(a, 0x0E6, 0);            // fog table from entry 0
  for (uint32_t i = 0; i < 3; ++i) set(a, 0x0E8, 0x100 + i);
  set(a, 0x2C0, 0x80000005);   // float uniform c5, float32 mode
  set(a, 0x2C1, 0x3E800000);
  set(a, 0x2C1, 0x3F000000);   // two of its four words
  set(a, 0x232, 2);            // fixed attribute 2
  set(a, 0x233, 0x11223344);
  set(a, 0x235, 0x55667788);   // two of its three words
  CHECK(a.status().stop == pica::Stop::kNone);

  const std::vector<uint8_t> saved = bytes(a);
  pica::Gpu b;
  CHECK(b.load_state(saved.data(), saved.size()));
  CHECK(same(a, b));
  rest(a);
  rest(b);
  CHECK(a.status().stop == pica::Stop::kNone && b.status().stop == pica::Stop::kNone);
  CHECK(same(a, b));
  uint32_t xyzw[4];
  CHECK(b.fixed_attribute(2, xyzw));
  CHECK(b.vsh().code[3] == 0x88000000 && b.fog_table()[3] == 0x1234);
  CHECK(b.vsh().f[5].f32 && b.vsh().f[5].x != 0);

  // Refused, and nothing changed: bytes of another size; a stopped processor's; a partial
  // uniform of four words already (pending_n_ 4: found by scanning for the byte that differs
  // between the processor with two pending words and one with three).
  pica::Gpu c;
  set(c, 0x0C0, 0x12345678);
  const std::vector<uint8_t> before = bytes(c);
  CHECK(!c.load_state(saved.data(), saved.size() - 1));
  CHECK(bytes(c) == before);
  pica::Gpu stopped;
  set(stopped, 0x2CB, 0);
  for (uint32_t i = 0; i < pica::kShaderCodeWords + 1; ++i) set(stopped, 0x2CC, i);   // past the end
  CHECK(stopped.status().stop == pica::Stop::kRegister);
  const std::vector<uint8_t> s = bytes(stopped);
  CHECK(!c.load_state(s.data(), s.size()));
  CHECK(bytes(c) == before);
  pica::Gpu two, three;
  for (pica::Gpu* g : {&two, &three}) {
    set(*g, 0x2C0, 0x80000005);
    set(*g, 0x2C1, 0x41);
    set(*g, 0x2C1, 0x42);
  }
  set(three, 0x2C1, 0x43);
  std::vector<uint8_t> t2 = bytes(two), t3 = bytes(three);
  size_t at = 0, diffs = 0;
  for (size_t i = 0; i < t2.size(); ++i)
    if (t2[i] == 2 && t3[i] == 3) at = i, ++diffs;
  CHECK(diffs == 1);
  t3[at] = 4;   // four pending words: pending_[pending_n_++] would write past the array
  CHECK(!c.load_state(t3.data(), t3.size()));
  CHECK(bytes(c) == before);

  // The other checks of load_state (pica.h): each byte found as the one byte that differs from
  // `from` to `to` in the way named, then set to what no list leaves; each is refused, nothing
  // changed. ('s falsification: dropping any one of these checks left t_state passing.)
  const auto one = [](const std::vector<uint8_t>& from, const std::vector<uint8_t>& to, uint8_t was,
                      uint8_t now) {
    size_t where = 0, n = 0;
    for (size_t i = 0; i < from.size(); ++i)
      if (from[i] == was && to[i] == now) where = i, ++n;
    CHECK(n == 1);
    return where;
  };
  const auto refused = [&](std::vector<uint8_t> b, size_t where, uint8_t value) {
    b[where] = value;
    CHECK(!c.load_state(b.data(), b.size()));
    CHECK(bytes(c) == before);
  };
  // A fixed attribute's word count (fixed_n_): 0 after FIXEDATTRIB_INDEX, 1 after a zero word
  // (the word's bytes stay 0; its register's written mask goes to 0xF, not 1). At most 3.
  pica::Gpu f0, f1;
  for (pica::Gpu* g : {&f0, &f1}) set(*g, 0x232, 2);
  set(f1, 0x233, 0);
  const std::vector<uint8_t> fb1 = bytes(f1);
  refused(fb1, one(bytes(f0), fb1, 0, 1), 7);
  // A register's written mask (written_): 0 before, 0xF after a write of value 0. At most 0xF.
  pica::Gpu w0, w1;
  set(w1, 0x0C0, 0);
  const std::vector<uint8_t> wb1 = bytes(w1);
  refused(wb1, one(bytes(w0), wb1, 0, 0xF), 0x1F);
  // The fog entries written (fog_set_) against their count (fog_written_): with two entries, the
  // flag of entry 2 (0 with two, 1 with three) set alone makes three flags for a count of two.
  pica::Gpu e2, e3;
  for (pica::Gpu* g : {&e2, &e3}) {
    set(*g, 0x0E6, 0);
    set(*g, 0x0E8, 0x100);
    set(*g, 0x0E8, 0x101);
  }
  set(e3, 0x0E8, 0x204);   // bytes 04 02: no other 0 -> 1
  const std::vector<uint8_t> eb2 = bytes(e2);
  CHECK(c.load_state(eb2.data(), eb2.size()));   // the unchanged bytes are taken
  c.load_state(before.data(), before.size());
  CHECK(bytes(c) == before);
  refused(eb2, one(eb2, bytes(e3), 0, 1), 1);
  return pass("state");
}
