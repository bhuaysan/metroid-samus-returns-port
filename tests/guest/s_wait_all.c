// expect-stop: WaitSynchronizationN for all of 1 handles
#include "guest_test.h"
// Waiting for all handles at once is not implemented.
void test_main(void) {
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  uint32_t h = e.r[1];
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 1, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  PASS("s_wait_all");           // reaching this line is the failure
}
