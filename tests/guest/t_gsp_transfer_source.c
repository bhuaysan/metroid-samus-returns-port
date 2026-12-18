#include "transfer_test.h"

// The size of a DisplayTransfer's SOURCE buffer follows the INPUT format: 4, 3, 2, 2, 2 bytes a
// pixel (3dbrew "GPU/External Registers", https://www.3dbrew.org/wiki/GPU/External_Registers,
// Framebuffer color formats). At 64x16 the buffer ends exactly at the end of the 0x2000 committed
// bytes, and each is accepted (s_gsp_transfer_src0-4 put it 8 bytes over). The two last cases
// have an output format that is smaller than the input's: the source still needs the input's
// size, and the output (in VRAM) is not read.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  // source offset, flags (input format << 8 | output format << 12)
  static const uint32_t off[7] = {0x1000, 0x1400, 0x1800, 0x1800, 0x1800, 0x1000, 0x1000};
  static const uint32_t flags[7] = {0x0000, 0x1100, 0x2200, 0x3300, 0x4400, 0x1000, 0x2000};
  for (uint32_t i = 0; i < 7; ++i) {
    dt_entry(GSP_QUEUE[0], DT_LINEAR + off[i], DT_VRAM, DT_DIM(64, 16), DT_DIM(64, 16), flags[i]);
    GSP_QUEUE[1] = 1;
    CHECK(gsp_trigger(dt_gsp) == 0);
  }
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 7 && vb_seen[0] == 4 && vb_seen[6] == 4);   // seven PPFs, no stop
  PASS("gsp_transfer_source");
}
