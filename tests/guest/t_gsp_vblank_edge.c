#include "vblank_test.h"

// 0x20 is the maximum PDC count (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): 0x1E unread entries plus a
// VBlank pair fill the count to exactly 0x20 without stopping.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  vb_int()[0] = 0;
  vb_int()[1] = 0x1E;                                 // unread entries
  CHECK(vb_wait(relay) == 0);
  CHECK(vb_int()[0] == 0 && vb_int()[1] == 0x20);
  CHECK(vb_list()[0x1E] == 2 && vb_list()[0x1F] == 3);
  PASS("gsp_vblank_edge");
}
