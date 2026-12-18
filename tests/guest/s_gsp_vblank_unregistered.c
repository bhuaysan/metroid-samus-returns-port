// expect-stop: no guest thread can run: every one is waiting or has ended
#include "vblank_test.h"

// No gsp::Gpu relay event registered: no VBlank pair can be delivered, so a thread waiting for
// an event nobody signals stops by name.
void test_main(void) {
  const uint32_t quiet = vb_new_event(0);
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_unregistered");   // reaching this line is the failure
}
