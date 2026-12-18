// expect-stop: WaitSynchronization1 on a session
#include "guest_test.h"
// A session is not one of the waitable kinds WaitSynchronization1 implements (events, threads,
// semaphores and mutexes); the handler stops by name instead of treating it as invalid or
// guessing a result.
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  CHECK(c.r[0] == 0);
  struct Regs w = {{c.r[1], 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x24, &w);
  PASS("s_wait_sync1_session");   // reaching this line is the failure
}
