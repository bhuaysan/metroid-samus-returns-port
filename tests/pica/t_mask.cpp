// Parameter masking: a write changes only the bytes its mask selects; mask 0 changes nothing;
// the mask holds for every parameter of a command; written() keeps the bytes.
#include "pica_test.h"

int main() {
  pica::Gpu g;
  const uint32_t list[] = {
      0xFFFFFFFF, hdr(0x101, 0xF, 0, false),  // GPUREG_BLEND_FUNC := FFFFFFFF
      0x000000AA, hdr(0x101, 0x1, 0, false),  // byte 0           -> FFFFFFAA
      0x12345678, hdr(0x101, 0x6, 0, false),  // bytes 1 and 2    -> FF3456AA
      0x9A000000, hdr(0x101, 0x8, 0, false),  // byte 3           -> 9A3456AA
      0x00000000, hdr(0x101, 0x0, 0, false),  // mask 0           -> unchanged
      0x55667788, hdr(0x102, 0x5, 0, false),  // GPUREG_LOGIC_OP, bytes 0 and 2 -> 00660088
      0x12345678, hdr(0x103, 0x0, 0, false),  // GPUREG_BLEND_COLOR, mask 0 -> never written
  };
  CHECK(g.submit(list, sizeof list / sizeof list[0]).stop == pica::Stop::kNone);
  CHECK(g.reg(0x101) == 0x9A3456AA);
  CHECK(g.written(0x101) == 0xF);
  CHECK(g.reg(0x102) == 0x00660088 && g.written(0x102) == 0x5);
  CHECK(g.reg(0x103) == 0 && g.written(0x103) == 0);

  // One header, two consecutive parameters, mask 0x3: the low half of 0x104 and of 0x105.
  const uint32_t fill[] = {0xFFFFFFFF, hdr(0x104, 0xF, 1, true), 0xFFFFFFFF, 0};
  const uint32_t half[] = {0x11112222, hdr(0x104, 0x3, 1, true), 0x33334444, 0};
  CHECK(g.submit(fill, 4).stop == pica::Stop::kNone);
  CHECK(g.submit(half, 4).stop == pica::Stop::kNone);
  CHECK(g.reg(0x104) == 0xFFFF2222 && g.reg(0x105) == 0xFFFF4444);
  return pass("mask");
}
