// expect-stop: no guest thread can run: every one is waiting or has ended
#include "vblank_test.h"

// A VBlank pair that wakes no thread and no thread sleeps: nothing can run any more, so the run
// stops at the pair instead of spinning.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  const uint32_t quiet = vb_new_event(0);
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_no_waiter");  // reaching this line is the failure
}
