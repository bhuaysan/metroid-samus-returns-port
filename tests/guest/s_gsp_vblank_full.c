// expect-stop: GSP VBlank: interrupt queue index 0 count 32
#include "vblank_test.h"

// 0x1F unread entries plus the VBlank pair: PDC0 makes the count 0x20, the maximum for PDC
// (3dbrew "GSP Shared Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue);
// PDC1 would make it 0x21, so the pair stops by name.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  vb_int()[0] = 0;
  vb_int()[1] = 0x1F;
  CHECK(vb_wait(relay) == 0);
  PASS("s_gsp_vblank_full");       // reaching this line is the failure
}
