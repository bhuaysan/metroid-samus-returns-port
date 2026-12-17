// expect-stop: FlushCacheRegions buffer 0x00000000+0x10
#include "gsp_test.h"
// FlushCacheRegions with a good first buffer and a bad second one: every listed buffer is checked, not only the first.
void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  volatile uint32_t* e = GSP_ENTRY(0);
  e[0] = 5;
  e[1] = 0x10000900u; e[2] = 0x10;
  e[3] = 0; e[4] = 0x10;
  GSP_QUEUE[1] = 1;
  gsp_trigger(gsp);
  PASS("s_gsp_flush_second");   // reaching this line is the failure
}
