// expect-stop: FlushCacheRegions without the rendering rights
#include "gsp_test.h"
// A flush (empty list) in a session that never called AcquireRight.
void test_main(void) {
  const uint32_t gsp = gsp_mapped(0);
  GSP_ENTRY(0)[0] = 5;
  GSP_QUEUE[1] = 1;
  gsp_trigger(gsp);
  PASS("s_gsp_flush_rights");   // reaching this line is the failure
}
