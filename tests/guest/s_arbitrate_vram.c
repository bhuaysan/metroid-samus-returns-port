// expect-stop: ArbitrateAddress address 0x1f000000: read-only memory
#include "guest_test.h"
// ArbitrateAddress type 2 (DECREMENT_AND_WAIT_IF_LESS_THAN) writes the word back. VRAM lies at
// 0x1F000000, 0x600000 bytes (3dbrew "Memory layout",
// https://www.3dbrew.org/wiki/Memory_layout, ARM11 User-land memory regions), and
// runtime/hle/ipc_gsp.cpp maps it read-only under an ASSUMPTION, so the handler must stop by
// name instead of letting the write fault.
void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // CreateAddressArbiter
  struct Regs s = {{a.r[1], 0x1F000000u, 2, 0, 0, 0}};
  svc_call(0x22, &s);                                  // type 2 on the first word of VRAM
  PASS("s_arbitrate_vram");   // reaching this line is the failure
}
