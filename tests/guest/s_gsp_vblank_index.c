// expect-stop: GSP VBlank: interrupt queue index 52 count 0
#include "vblank_test.h"

// An index past the 0x34-entry interrupt list (0x34 = 52; 3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): the VBlank pair stops by name.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  vb_int()[0] = 0x34;
  vb_int()[1] = 0;
  CHECK(vb_wait(relay) == 0);
  PASS("s_gsp_vblank_index");      // reaching this line is the failure
}
