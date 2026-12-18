// expect-stop: IsRegistered AppID 0x00000401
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
// Only 0x400 and the Home Menu 0x101 are answered; another AppID stops.
void test_main(void) {
  init();
  t_cmd()[0] = 0x00090040u; t_cmd()[1] = 0x401; send();
  PASS("s_apt_isregistered_appid");   // reaching this line is the failure
}
