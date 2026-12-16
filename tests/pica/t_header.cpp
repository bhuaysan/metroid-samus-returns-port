// Header decoding: one command, extra parameters to one id and in consecutive mode, the
// padding word, and an extra-parameter count that needs all 8 bits of its field.
#include "pica_test.h"

int main() {
  pica::Gpu g;
  // One 8-byte command: GPUREG_VIEWPORT_WIDTH (0x041) := 0x11223344.
  const uint32_t one[] = {0x11223344, hdr(0x041, 0xF, 0, false)};
  CHECK(g.submit(one, 2).stop == pica::Stop::kNone);
  CHECK(g.reg(0x041) == 0x11223344);

  // Not consecutive: three parameters to 0x042, the last one stays; 0x043, 0x044 untouched.
  const uint32_t same[] = {0xA0, hdr(0x042, 0xF, 2, false), 0xA1, 0xA2};
  CHECK(g.submit(same, 4).stop == pica::Stop::kNone);
  CHECK(g.reg(0x042) == 0xA2 && g.reg(0x043) == 0 && g.reg(0x044) == 0);

  // Consecutive: 0x04D, 0x04E, 0x04F get one parameter each.
  const uint32_t inc[] = {0xB0, hdr(0x04D, 0xF, 2, true), 0xB1, 0xB2};
  CHECK(g.submit(inc, 4).stop == pica::Stop::kNone);
  CHECK(g.reg(0x04D) == 0xB0 && g.reg(0x04E) == 0xB1 && g.reg(0x04F) == 0xB2);

  // One extra parameter: three words, then a padding word, then the next command.
  const uint32_t pad[] = {0xC0, hdr(0x0C0, 0xF, 1, true), 0xC1, 0xDEADBEEF, 0xD0, hdr(0x0C2, 0xF, 0, false)};
  CHECK(g.submit(pad, 6).stop == pica::Stop::kNone);
  CHECK(g.reg(0x0C0) == 0xC0 && g.reg(0x0C1) == 0xC1 && g.reg(0x0C2) == 0xD0);

  // 0x81 extra parameters (bit 27 of the header), odd, so padded: 2 + 0x81 + 1 words, all to
  // 0x2C1, then one more command. 0x2C1 is the float-uniform FIFO: its index is set first (t_vsh).
  const uint32_t at[] = {0x80000000, hdr(0x2C0, 0xF, 0, false)};
  CHECK(g.submit(at, 2).stop == pica::Stop::kNone);
  uint32_t big[2 + 0x81 + 1 + 2];
  big[0] = 0;
  big[1] = hdr(0x2C1, 0xF, 0x81, false);
  for (uint32_t k = 1; k <= 0x81; ++k) big[1 + k] = 0x1000 + k;
  big[2 + 0x81] = 0;  // padding
  big[2 + 0x81 + 1] = 0xE0;
  big[2 + 0x81 + 2] = hdr(0x0C3, 0xF, 0, false);
  CHECK(g.submit(big, sizeof big / sizeof big[0]).stop == pica::Stop::kNone);
  CHECK(g.reg(0x2C1) == 0x1081 && g.reg(0x0C3) == 0xE0);

  // Bits 28-30 are unused: set, they change nothing. Not consecutive (bit 31 clear) all three
  // parameters go to 0x0D0; with bit 31 set they go to 0x0E0, 0x0E1, 0x0E2.
  const uint32_t unused[] = {0x01, hdr(0x0D0, 0xF, 2, false) | 0x70000000u, 0x02, 0x03,
                             0x11, hdr(0x0E0, 0xF, 2, true) | 0x70000000u, 0x12, 0x13};
  CHECK(g.submit(unused, 8).stop == pica::Stop::kNone);
  CHECK(g.reg(0x0D0) == 0x03 && g.reg(0x0D1) == 0);
  CHECK(g.reg(0x0E0) == 0x11 && g.reg(0x0E1) == 0x12 && g.reg(0x0E2) == 0x13);

  // An empty list is processed: nothing happens.
  CHECK(g.submit(nullptr, 0).stop == pica::Stop::kNone);
  return pass("header");
}
