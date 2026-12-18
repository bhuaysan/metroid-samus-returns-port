// expect-stop: TriggerCmdReqQueue status 0x0 flags 0x1
#include "gsp_test.h"
// A non-zero flags byte in the queue header: told apart from status by the text.
void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  GSP_QUEUE[3] = 1;
  GSP_QUEUE[1] = 1;
  GSP_ENTRY(0)[0] = 5;
  gsp_trigger(gsp);
  PASS("s_gsp_queue_flags");   // reaching this line is the failure
}
