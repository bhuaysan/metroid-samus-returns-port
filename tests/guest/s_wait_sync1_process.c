// expect-stop: WaitSynchronization1 on the current process
#include "guest_test.h"
// 0xFFFF8001 names the active process (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC, special-purpose handles; "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading, Synchronization: "KProcess: Waits until the
// process exits/is terminated"). Process waits are not implemented, so WaitSynchronization1
// must stop by name instead of answering an invalid handle.
void test_main(void) {
  struct Regs w = {{0xFFFF8001u, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x24, &w);
  PASS("s_wait_sync1_process");   // reaching this line is the failure
}
