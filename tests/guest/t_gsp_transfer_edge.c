#include "transfer_test.h"

// The size of a DisplayTransfer's output buffer follows the OUTPUT format: 4, 3, 2, 2, 2 bytes
// a pixel (3dbrew "GPU/External Registers", https://www.3dbrew.org/wiki/GPU/External_Registers,
// Framebuffer color formats). At 64x16 the buffer ends exactly at the end of the 0x2000 committed
// bytes, and each is accepted (the s_gsp_transfer_edge* programs put it 8 bytes over).
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  // output offset, flags (input format << 8 | output format << 12)
  static const uint32_t off[5] = {0x1000, 0x1400, 0x1800, 0x1800, 0x1800};
  static const uint32_t flags[5] = {0x0000, 0x1100, 0x2000, 0x3000, 0x4000};
  for (uint32_t i = 0; i < 5; ++i) {
    dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR + off[i], DT_DIM(64, 16), DT_DIM(64, 16), flags[i]);
    GSP_QUEUE[1] = 1;
    CHECK(gsp_trigger(dt_gsp) == 0);
  }
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 5 && vb_seen[0] == 4 && vb_seen[4] == 4);   // five PPFs, no stop
  PASS("gsp_transfer_edge");
}
