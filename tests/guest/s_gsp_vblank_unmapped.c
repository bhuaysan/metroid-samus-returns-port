// expect-stop: no guest thread can run: every one is waiting or has ended
#include "vblank_test.h"

// RegisterInterruptRelayQueue without mapping its shared memory block: no VBlank pair can be
// delivered, so its grid points are skipped and the relay event is never signalled. Main waits
// on the relay event itself: a VBlank raised without the block would wake it and reach PASS.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 0);
  CHECK(vb_wait(relay) == 0);
  PASS("s_gsp_vblank_unmapped");   // reaching this line is the failure
}
