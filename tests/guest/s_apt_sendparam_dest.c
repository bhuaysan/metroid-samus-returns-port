// expect-stop: SendParameter from 0x300 to 0x401 command 0x10
#include "apt_test.h"
static uint32_t apt;
static uint32_t send(void) {
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
static void init(void) {
  apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  send();
}
// Only the parameter for the Home Menu is taken; no other applet runs here.
static uint8_t buf[0x20];
void test_main(void) {
  init();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000C0104u; cmd[1] = 0x300; cmd[2] = 0x401; cmd[3] = 0x10; cmd[4] = 0x20;
  cmd[5] = 0; cmd[6] = 0; cmd[7] = (0x20u << 14) | 2; cmd[8] = (uint32_t)buf;
  send();
  PASS("s_apt_sendparam_dest");   // reaching this line is the failure
}
