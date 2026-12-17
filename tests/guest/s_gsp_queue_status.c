// expect-stop: TriggerCmdReqQueue status 0x1 flags 0x0
#include "gsp_test.h"
// A non-zero status byte in the queue header (nothing here writes one).
void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  GSP_QUEUE[2] = 1;
  GSP_QUEUE[1] = 1;
  GSP_ENTRY(0)[0] = 5;
  gsp_trigger(gsp);
  PASS("s_gsp_queue_status");   // reaching this line is the failure
}
