#include "gsp_test.h"

// A full queue (count 15, the most the queue holds: 15 entries of 8 words at +0x20) runs all
// 15 entries and leaves the index where it began. One entry's list stops at its first size 0
// although a later pair is bad: that buffer is skipped and the later pair is not looked at
// (3dbrew "GSP Shared Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory,
// FlushCacheRegions: a size 0 buffer is skipped and subsequent buffers are not processed).
void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  for (uint32_t i = 0; i < 15; ++i) GSP_ENTRY(i)[0] = 5;
  volatile uint32_t* e = GSP_ENTRY(4);
  e[1] = 0x10000900u; e[2] = 0;                       // the list ends here
  e[3] = 0; e[4] = 0x10;                              // a buffer at address 0: never looked at
  GSP_QUEUE[1] = 15;
  CHECK(gsp_trigger(gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 0 && GSP_QUEUE[1] == 0);      // 15 commands, index 15 wraps to 0
  PASS("gsp_queue_full");
}
