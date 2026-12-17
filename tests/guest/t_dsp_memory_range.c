#include "dsp_edge_test.h"

// LoadComponent registers DSP memory (0x1FF00000, 0x80000 bytes; 3dbrew "Memory layout",
// https://www.3dbrew.org/wiki/Memory_layout) with the guest ranges, so a handler accepts a
// buffer in it - including one that ends on its last byte - and ReadPipeIfPossible writes there.
// Without the registration the request would stop by name.
void test_main(void) {
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  volatile uint16_t* last = (volatile uint16_t*)0x1FF7FFFEu;   // the last two bytes
  *last = 0xFFFFu;
  dsp_read_raw(dsp, 2, 0, 2, (2u << 14) | 2, 0x1FF7FFFEu);
  CHECK(t_cmd()[0] == 0x00100082u && t_cmd()[1] == 0 && t_cmd()[2] == 2);
  CHECK(*last == 15);                                 // the count of structures
  volatile uint16_t* first = (volatile uint16_t*)0x1FF00000u;   // and the first two bytes
  dsp_read_raw(dsp, 2, 0, 30, (30u << 14) | 2, 0x1FF00000u);
  CHECK(t_cmd()[1] == 0 && t_cmd()[2] == 30);
  CHECK(*first == 0x8000);                            // the first structure's DSP address
  PASS("dsp_memory_range");
}
