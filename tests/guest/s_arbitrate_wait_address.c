// expect-stop: ArbitrateAddress address 0x00000004
#include "guest_test.h"
// The address check applies to a wait too, not only to SIGNAL (s_arbitrate_address).
void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // CreateAddressArbiter
  struct Regs w = {{a.r[1], 4, 1, 1, 0, 0}};
  svc_call(0x22, &w);                                  // WAIT_IF_LESS_THAN on an unmapped address
  PASS("s_arbitrate_wait_address");   // reaching this line is the failure
}
