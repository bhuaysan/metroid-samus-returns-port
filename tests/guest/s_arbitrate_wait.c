// expect-stop: ArbitrateAddress type 3
#include "guest_test.h"
static uint32_t word;
void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // CreateAddressArbiter
  struct Regs w = {{a.r[1], (uint32_t)&word, 3, 1, 1000, 0}};
  svc_call(0x22, &w);                                  // WAIT_IF_LESS_THAN_TIMEOUT, 1 us
  PASS("s_arbitrate_wait");      // reaching this line is the failure
}
