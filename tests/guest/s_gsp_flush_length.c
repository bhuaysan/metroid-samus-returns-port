// expect-stop: FlushCacheRegions buffer 0x10000ff0+0x20
#include "gsp_test.h"
// FlushCacheRegions with a buffer that starts inside the shared memory and ends 0x10 bytes past it: the whole length is checked, not its first byte.
void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  volatile uint32_t* e = GSP_ENTRY(0);
  e[0] = 5;
  e[1] = 0x10000FF0u; e[2] = 0x20;
  GSP_QUEUE[1] = 1;
  gsp_trigger(gsp);
  PASS("s_gsp_flush_length");   // reaching this line is the failure
}
