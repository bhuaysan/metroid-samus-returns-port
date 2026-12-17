// expect-stop: ArbitrateAddress type 4
#include "guest_test.h"
// Type 4 (DECREMENT_AND_WAIT_IF_LESS_THAN_TIMEOUT) has a timeout and stops by name.
static uint32_t word;
void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // CreateAddressArbiter
  struct Regs w = {{a.r[1], (uint32_t)&word, 4, 1, 1000, 0}};
  svc_call(0x22, &w);
  PASS("s_arbitrate_type4");     // reaching this line is the failure
}
