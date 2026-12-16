// The edge values of the two conditional stops, and the last words of a list.
//   0x233-0x235 stop while the LOW NIBBLE of 0x232 is 0xF (immediate-mode vertex submission)
//   or 0xC-0xE (no such fixed attribute);
//   0x125 stops while the LOW TWO BITS of 0x100 are 1 (gas mode).
// t_stop tries one value that does and a few that do not; here every value of the low byte and
// some with high bits set, so a mask of 3 bits or a mask of 4 bits for the mode cannot pass.
#include <sys/mman.h>
#include <unistd.h>

#include "pica_test.h"

static bool stops_at(const pica::Status& s, uint32_t id) {
  return s.stop == pica::Stop::kRegister && s.id == id;
}

int main() {
  // 0x232 = v, then a write to 0x233/0x234/0x235/0x236: only the first three can stop, and only
  // when v's low nibble is 0xF.
  static const uint32_t high[] = {0x0, 0xFFFFFF00u, 0x7FFFFF00u};  // the bits above the low byte
  for (uint32_t id = 0x233; id <= 0x236; ++id) {
    for (uint32_t v = 0; v < 0x100; ++v) {
      for (uint32_t h : high) {
        const uint32_t value = h | v;
        pica::Gpu g;
        g.begin_frame(3);
        const uint32_t list[] = {value, hdr(0x232, 0xF, 0, false), 0x44, hdr(id, 0xF, 0, false)};
        const pica::Status s = g.submit(list, 4);
        // 0xF: immediate mode; 0xC-0xE: no such fixed attribute.
        if (id <= 0x235 && (value & 0xF) >= 0xC) {
          CHECK(stops_at(s, id) && s.frame == 3);
          CHECK(g.reg(id) == 0x44);  // stored first
        } else {
          CHECK(s.stop == pica::Stop::kNone && g.reg(id) == 0x44);
        }
      }
    }
  }

  // The state is the CURRENT value: leaving 0xF lets the data registers through again, and
  // writing 0x232 itself, or a neighbour below 0x233, never stops.
  pica::Gpu a;
  const uint32_t leave[] = {0xF, hdr(0x232, 0xF, 0, false), 0x7, hdr(0x232, 0xF, 0, false),
                            0x55, hdr(0x233, 0xF, 0, false), 0x1, hdr(0x231 - 1, 0xF, 0, false)};
  CHECK(a.submit(leave, 8).stop == pica::Stop::kNone && a.reg(0x233) == 0x55);
  pica::Gpu b;
  const uint32_t again[] = {0xF, hdr(0x232, 0xF, 0, false), 0xF, hdr(0x232, 0xF, 0, false),
                            0x2, hdr(0x230, 0xF, 0, false)};
  CHECK(b.submit(again, 6).stop == pica::Stop::kNone);

  // 0x100 = v: 0x125 stops iff v & 3 == 1, for every low byte and with high bits set.
  for (uint32_t v = 0; v < 0x100; ++v) {
    for (uint32_t h : high) {
      const uint32_t value = h | v;
      pica::Gpu g;
      g.begin_frame(8);
      const uint32_t list[] = {value, hdr(0x100, 0xF, 0, false), 0x9, hdr(0x125, 0xF, 0, false)};
      const pica::Status s = g.submit(list, 4);
      if ((value & 3) == 1) {
        CHECK(stops_at(s, 0x125) && s.frame == 8 && g.reg(0x125) == 9);
      } else {
        CHECK(s.stop == pica::Stop::kNone && g.reg(0x125) == 9);
      }
    }
  }

  // The mode is read as it stands when 0x125 is written (runtime/pica/pica.cpp): a write made
  // before gas mode is selected goes through; selecting the mode afterwards is not a stop; the
  // next write to 0x125 is.
  pica::Gpu c;
  c.begin_frame(4);
  const uint32_t before[] = {0x6, hdr(0x125, 0xF, 0, false), 0x1, hdr(0x100, 0xF, 0, false)};
  CHECK(c.submit(before, 4).stop == pica::Stop::kNone && c.reg(0x125) == 6 && c.reg(0x100) == 1);
  const uint32_t after[] = {0x7, hdr(0x125, 0xF, 0, false), 0x8, hdr(0x041, 0xF, 0, false)};
  CHECK(stops_at(c.submit(after, 4), 0x125) && c.reg(0x125) == 7 && c.reg(0x041) == 0);
  // A masked write keeps the other bytes of 0x100: mask 0 and mask 0xE change no mode bit.
  pica::Gpu d;
  const uint32_t masked[] = {0x1, hdr(0x100, 0xF, 0, false), 0xFFFFFF00u, hdr(0x100, 0xE, 0, false),
                             0x0, hdr(0x100, 0x0, 0, false), 0x1, hdr(0x125, 0x0, 0, false)};
  CHECK(stops_at(d.submit(masked, 8), 0x125) && d.reg(0x100) == 0xFFFFFF01u);

  // The last words of a list. Each command, with 0..6 extra parameters, ends exactly at the end
  // of a page whose next page is PROT_NONE: a read of the padding word's neighbour, or of a
  // word beyond the command, is a SIGSEGV (a failed test). A padded command (odd extra count)
  // carries its padding word at the very end. t_malformed does this for two shapes.
  const size_t page = size_t(sysconf(_SC_PAGESIZE));
  void* m = mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(m != MAP_FAILED);
  CHECK(mprotect(static_cast<char*>(m) + page, page, PROT_NONE) == 0);
  uint32_t* end = reinterpret_cast<uint32_t*>(static_cast<char*>(m) + page);
  for (uint32_t extra = 0; extra <= 6; ++extra) {
    const size_t size = 2 + extra + (extra & 1);
    uint32_t* cmd = end - size;
    cmd[0] = 0x100 + extra;                           // the first parameter
    cmd[1] = hdr(0x041, 0xF, extra, true);            // consecutive: 0x041 .. 0x041 + extra
    for (uint32_t k = 1; k <= extra; ++k) cmd[1 + k] = 0x100 + extra + k;
    if (extra & 1) cmd[size - 1] = 0xDEADBEEF;        // the padding word: never a parameter
    pica::Gpu g;
    CHECK(g.submit(cmd, size).stop == pica::Stop::kNone);
    CHECK(g.reg(0x041) == 0x100 + extra);
    for (uint32_t k = 1; k <= extra; ++k) CHECK(g.reg(0x041 + k) == 0x100 + extra + k);
    CHECK(g.reg(0x041 + extra + 1) == 0);
    // The same command with its last word cut off: a named stop, and nothing written when the
    // cut word is the padding or a parameter.
    pica::Gpu t;
    t.begin_frame(9);
    CHECK(line_is(t.submit(cmd, size - 1), "pica: STOP truncated command at word 0 frame 9"));
    CHECK(t.reg(0x041) == 0);
  }
  CHECK(munmap(m, 2 * page) == 0);
  return pass("edges");
}
