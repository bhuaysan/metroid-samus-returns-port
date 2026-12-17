// expect-stop: ExitThread while holding 1 mutex(es)
#include "guest_test.h"
static uint64_t stack[256];
static uint32_t lock;
static void holder(uint32_t arg) {                     // priority 0x18: runs at once
  (void)arg;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&lock, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                  // takes the lock
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                  // ExitThread while holding it
}
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x00010040u; cmd[1] = 0;                    // GetLockHandle
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  lock = cmd[5];
  struct Regs t = {{0x18, (uint32_t)holder, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  PASS("s_exit_holding_mutex");  // reaching this line is the failure
}
