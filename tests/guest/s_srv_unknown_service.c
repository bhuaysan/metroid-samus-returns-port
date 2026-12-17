// expect-stop: GetServiceHandle 'zz:TEST'
#include "guest_test.h"
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x543A7A7Au; cmd[2] = 0x00545345u; cmd[3] = 7; cmd[4] = 0;   // "zz:TEST"
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_srv_unknown_service"); // reaching this line is the failure
}
