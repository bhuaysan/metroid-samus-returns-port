// expect-stop: TriggerCmdReqQueue GX command 0x00010005
#include "gsp_test.h"
// FlushCacheRegions with the header's stop-processing bit set (byte 2 bit 0, 3dbrew "GSP
// Shared Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory): not run.
void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  GSP_ENTRY(0)[0] = 0x10005u;   // size 0 in the list: the flush itself is harmless
  GSP_QUEUE[1] = 1;
  gsp_trigger(gsp);
  PASS("s_gsp_queue_stop_bit");   // reaching this line is the failure
}
