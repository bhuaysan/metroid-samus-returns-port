// expect-stop: Initialize AppID 0x00000301 AppletAttr 0x00000000
#include "guest_test.h"
// The AppID half of the Initialize check. s_apt_initialize_attr changes only the AppletAttr, so
// it passes with the AppID test removed; this one changes only the AppID.
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x00020080u; cmd[1] = 0x301; cmd[2] = 0;   // Initialize, AppID 0x301 (not 0x300)
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_initialize_appid");  // reaching this line is the failure
}
