// expect-stop: PrepareToJumpToHomeMenu a second time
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
// The game prepares once per HOME; a second prepare before JumpToHomeMenu is on no page.
void test_main(void) {
  init();
  t_cmd()[0] = 0x002B0000u; send();
  t_cmd()[0] = 0x002B0000u; send();
  PASS("s_apt_home_prepare_twice");   // reaching this line is the failure
}
