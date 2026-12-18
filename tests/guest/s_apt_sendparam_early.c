// expect-stop: SendParameter before Initialize
#include "apt_test.h"
static uint8_t buf[0x20];
// SendParameter before APT:Initialize has no resume event to signal: stop by name.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000C0104u; cmd[1] = 0x300; cmd[2] = 0x101; cmd[3] = 0x10; cmd[4] = 0x20;
  cmd[5] = 0; cmd[6] = 0; cmd[7] = (0x20u << 14) | 2; cmd[8] = (uint32_t)buf;
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_sendparam_early");   // reaching this line is the failure
}
