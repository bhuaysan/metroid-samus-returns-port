// expect-stop: AcquireRight flag 0x0 process 0xffff8000
#include "gsp_test.h"
// AcquireRight with flag 0 and the current thread's pseudo-handle instead of the process: only the process check can stop it.
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8000u);
  PASS("s_gsp_acquire_process");   // reaching this line is the failure
}
