// expect-stop: ReleaseMutex on a mutex this thread does not hold
#include "guest_test.h"
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x00010040u; cmd[1] = 0;                    // GetLockHandle: free at start
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  struct Regs m = {{cmd[5], 0, 0, 0, 0, 0}};
  svc_call(0x14, &m);                                  // ReleaseMutex without having locked it
  PASS("s_release_not_owner");   // reaching this line is the failure
}
