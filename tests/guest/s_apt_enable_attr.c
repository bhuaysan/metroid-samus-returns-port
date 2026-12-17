// expect-stop: Enable AppletAttr 0x00000001
#include "guest_test.h"
// Enable with a non-zero AppletAttr, after a valid Initialize, must stop on that.
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize: answered
  svc_call(0x32, &q);
  cmd[0] = 0x00030040u; cmd[1] = 1;                    // Enable, AppletAttr 1
  struct Regs e = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &e);
  PASS("s_apt_enable_attr");   // reaching this line is the failure
}
