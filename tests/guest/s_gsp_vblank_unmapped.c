// expect-stop: no guest thread can run: every one is waiting or has ended
#include "vblank_test.h"

// RegisterInterruptRelayQueue without mapping its shared memory block: no VBlank pair can be
// delivered, so its grid points are skipped and a thread waiting for an event nobody signals
// stops by name.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 0);
  const uint32_t quiet = vb_new_event(0);
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_unmapped");   // reaching this line is the failure
}
