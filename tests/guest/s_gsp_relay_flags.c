// expect-stop: RegisterInterruptRelayQueue flags 0x0 handle
#include "gsp_test.h"
// RegisterInterruptRelayQueue with flags 0 and a real event: only the flags check can stop it.
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_register(gsp, 0, 0, gsp_new_event());
  PASS("s_gsp_relay_flags");   // reaching this line is the failure
}
