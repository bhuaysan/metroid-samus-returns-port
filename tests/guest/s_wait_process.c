// expect-stop: WaitSynchronizationN on the current process
#include "guest_test.h"
// 0xFFFF8001 names the active process (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC, special-purpose handles; "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading, Synchronization: "KProcess: Waits until the
// process exits/is terminated"). Process waits are not implemented, so WaitSynchronizationN
// must stop by name instead of answering an invalid handle.
void test_main(void) {
  uint32_t handle = 0xFFFF8001u;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&handle, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  PASS("s_wait_process");   // reaching this line is the failure
}
