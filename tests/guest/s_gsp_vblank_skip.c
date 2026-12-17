// expect-stop: no guest thread can run: every one is waiting or has ended
#include "vblank_test.h"

// Flags bit 0 skips PDC (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): no VBlank pair is queued, so
// its grid points are skipped and a thread waiting for an event nobody signals stops by name.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  vb_int()[3] = 1;                                    // skip PDC
  const uint32_t quiet = vb_new_event(0);
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_skip");       // reaching this line is the failure
}
