// expect-stop: no guest thread can run: every one is waiting or has ended
#include "guest_test.h"
static uint32_t word;
void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // CreateAddressArbiter
  struct Regs w = {{a.r[1], (uint32_t)&word, 1, 1, 0, 0}};
  svc_call(0x22, &w);                                  // 0 < 1: the only thread sleeps
  PASS("s_arbitrate_sleep");     // reaching this line is the failure
}
