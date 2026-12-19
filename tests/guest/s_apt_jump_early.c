// expect-stop: JumpToHomeMenu before Initialize
#include "apt_test.h"
// JumpToHomeMenu after PrepareToJumpToHomeMenu but before APT:Initialize has no resume event to
// signal: stop by name.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x002B0000u;                               // PrepareToJumpToHomeMenu
  struct Regs p = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &p);
  cmd[0] = 0x002C0044u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0; cmd[4] = 2; cmd[5] = 0;
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_jump_early");   // reaching this line is the failure
}
