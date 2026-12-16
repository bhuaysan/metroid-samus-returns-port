// Malformed lists end with a named stop, never a read past the end: a list cut inside a
// command (a lone word, a parameter count past the end, a missing padding word), and register
// ids beyond 0x2FF, the last row of the saved page.
#include <sys/mman.h>
#include <unistd.h>

#include "pica_test.h"

int main() {
  // A lone word: no header.
  pica::Gpu a;
  a.begin_frame(2);
  const uint32_t lone[] = {0x12345678};
  CHECK(line_is(a.submit(lone, 1), "pica: STOP truncated command at word 0 frame 2"));

  // The second command announces 3 extra parameters, the list has 1: nothing of it is written.
  pica::Gpu b;
  b.begin_frame(3);
  const uint32_t past[] = {1, hdr(0x041, 0xF, 0, false), 2, hdr(0x042, 0xF, 3, true), 3};
  CHECK(line_is(b.submit(past, 5), "pica: STOP truncated command at word 2 frame 3"));
  CHECK(b.reg(0x041) == 1 && b.reg(0x042) == 0);

  // One extra parameter and no padding word after it: 3 words of a 4-word command.
  pica::Gpu c;
  c.begin_frame(4);
  const uint32_t nopad[] = {1, hdr(0x041, 0xF, 1, true), 2};
  CHECK(line_is(c.submit(nopad, 3), "pica: STOP truncated command at word 0 frame 4"));
  CHECK(c.reg(0x041) == 0 && c.reg(0x042) == 0);

  // Ids past the register file: 0x300 (nothing after it is processed, in this list or a later
  // one), 0xFFFF, and a consecutive run from 0x2FE that stops at its third parameter.
  pica::Gpu d;
  d.begin_frame(5);
  const uint32_t r300[] = {0, hdr(0x300, 0xF, 0, false), 7, hdr(0x041, 0xF, 0, false)};
  CHECK(line_is(d.submit(r300, 4), "pica: STOP 0x300 frame 5"));
  const uint32_t later[] = {8, hdr(0x042, 0xF, 0, false)};
  CHECK(line_is(d.submit(later, 2), "pica: STOP 0x300 frame 5"));
  CHECK(d.reg(0x041) == 0 && d.reg(0x042) == 0);
  pica::Gpu e;
  const uint32_t rffff[] = {0, hdr(0xFFFF, 0xF, 0, false)};
  CHECK(line_is(e.submit(rffff, 2), "pica: STOP 0xFFFF frame 0"));
  pica::Gpu f;
  f.begin_frame(6);
  const uint32_t run[] = {0xA, hdr(0x2FE, 0xF, 3, true), 0xB, 0xC, 0xD, 0};
  CHECK(line_is(f.submit(run, 6), "pica: STOP 0x300 frame 6"));
  CHECK(f.reg(0x2FE) == 0xA && f.reg(0x2FF) == 0xB);

  // No read past the end, observed without a sanitizer: the list ends at the last word of a
  // page and the next page is PROT_NONE, so a read of one word too many is a SIGSEGV (a failed
  // test). First a lone word (the header must not be read), then a complete padded command
  // that ends exactly at the page end.
  const size_t page = size_t(sysconf(_SC_PAGESIZE));
  void* m = mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(m != MAP_FAILED);
  CHECK(mprotect(static_cast<char*>(m) + page, page, PROT_NONE) == 0);
  uint32_t* end = reinterpret_cast<uint32_t*>(static_cast<char*>(m) + page);
  end[-1] = hdr(0x041, 0xF, 0, false);  // looks like a header, but it is the lone parameter
  pica::Gpu h;
  h.begin_frame(1);
  CHECK(line_is(h.submit(end - 1, 1), "pica: STOP truncated command at word 0 frame 1"));
  CHECK(h.reg(0x041) == 0);
  end[-4] = 0xAA;
  end[-3] = hdr(0x0C0, 0xF, 1, true);
  end[-2] = 0xBB;
  end[-1] = 0;  // padding
  pica::Gpu k;
  CHECK(k.submit(end - 4, 4).stop == pica::Stop::kNone);
  CHECK(k.reg(0x0C0) == 0xAA && k.reg(0x0C1) == 0xBB);
  munmap(m, 2 * page);
  return pass("malformed");
}
