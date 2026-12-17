// expect-stop: ndm:u SuspendScheduler in background (word 1 0x12345601)
#include "ndm_test.h"
void test_main(void) {
  const uint32_t session = ndm_open_session();
  // Low byte 1 asks for background SuspendScheduler (3dbrew "NDMU:SuspendScheduler",
  // https://www.3dbrew.org/wiki/NDMU:SuspendScheduler); the bits above it are leftovers.
  ndm_suspend_scheduler(session, 0x12345601u);
  PASS("s_ndm_suspend_background");  // reaching this line is the failure
}
