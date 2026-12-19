// expect-stop: SendCaptureBufferInfo size 0x10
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
// A capture buffer of a size other than 0x20 is not answered.
static uint8_t buf[0x20];
void test_main(void) {
  init();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00400042u; cmd[1] = 0x10; cmd[2] = (0x10u << 14) | 2; cmd[3] = (uint32_t)buf;
  send();
  PASS("s_apt_capture_size");   // reaching this line is the failure
}
