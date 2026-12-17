// expect-stop: unimplemented svc 0x24 WaitSynchronization1
// svc 0x24 has no handler and must stop by name. This title does call it (docs/titles/msr.md,
// section 1), but this ticket imports WaitSynchronizationN only and keeps WaitSynchronization1
// as SVC_TODO. Its register interface is documented on the saved 3dbrew "Kernel ABI" page
// (https://www.3dbrew.org/wiki/Kernel_ABI, 0x24 row: r0 handle, r2-r3 s64 timeout, r0 result),
// so the stop is the unimplemented handler, not missing register documentation.
#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0xFFFF8000u, 0, 0, 0, 0, 0}};   // the current-thread alias, timeout 0
  svc_call(0x24, &a);
  PASS("s_wait_sync1");  // reaching this line is the failure
}
