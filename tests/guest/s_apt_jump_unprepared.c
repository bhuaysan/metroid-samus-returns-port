// expect-stop: JumpToHomeMenu without PrepareToJumpToHomeMenu
#include "apt_test.h"
void test_main(void) {   // the jump comes after its preparation only
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  static uint8_t param[0x10];
  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 0x10;   // the start parameter, received
  cmd[0x40] = (0x10u << 14) | 2; cmd[0x41] = (uint32_t)param;
  struct Regs p = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &p);
  cmd[0] = 0x002C0044u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0; cmd[4] = 2; cmd[5] = 0;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_jump_unprepared");   // reaching this line is the failure
}
