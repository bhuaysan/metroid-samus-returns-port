// expect-stop: Enable a second time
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
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize: answered
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  cmd[0] = 0x00030040u; cmd[1] = 0;                    // Enable: answered
  struct Regs e = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &e);
  cmd[0] = 0x00030040u; cmd[1] = 0;                    // Enable again
  struct Regs e2 = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &e2);
  PASS("s_apt_enable_twice");    // reaching this line is the failure
}
