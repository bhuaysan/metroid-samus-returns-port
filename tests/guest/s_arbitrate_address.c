// expect-stop: ArbitrateAddress address 0x00000004
#include "guest_test.h"
void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // CreateAddressArbiter
  struct Regs s = {{a.r[1], 4, 0, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x22, &s);                                  // SIGNAL an address outside guest memory
  PASS("s_arbitrate_address");   // reaching this line is the failure
}
