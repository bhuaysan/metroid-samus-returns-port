// expect-stop: TriggerCmdReqQueue before the shared memory is mapped
#include "gsp_test.h"
// The block is registered but never mapped: only the 'mapped' test stops it (s_gsp_trigger_unmapped never registers; both give the same text).
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_register(gsp, 1, 0, gsp_new_event());
  gsp_trigger(gsp);
  PASS("s_gsp_trigger_registered");   // reaching this line is the failure
}
