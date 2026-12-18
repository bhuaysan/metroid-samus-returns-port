// expect-stop: RegisterInterruptRelayQueue flags 0x1 handle
#include "gsp_test.h"
// RegisterInterruptRelayQueue with descriptor 0x10 and a real event: only the descriptor check can stop it (the stop text does not name it).
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_register(gsp, 1, 0x10, gsp_new_event());
  PASS("s_gsp_relay_desc");   // reaching this line is the failure
}
