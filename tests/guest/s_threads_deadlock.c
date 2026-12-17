// expect-stop: no guest thread can run
#include "guest_test.h"
void test_main(void) {
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // an event nobody will ever signal
  uint32_t h = e.r[1];
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  PASS("s_threads_deadlock");   // reaching this line is the failure
}
