// expect-stop: Initialize AppID 0x00000300 AppletAttr 0x00000001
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
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 1;   // Initialize, AppletPos 1 = POS_APPLIB
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_initialize_attr");  // reaching this line is the failure
}
