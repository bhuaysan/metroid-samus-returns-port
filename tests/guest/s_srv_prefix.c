// expect-stop: GetServiceHandle 'APT'
#include "guest_test.h"
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000055u; cmd[3] = 3; cmd[4] = 0;   // "APT", length 3
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_srv_prefix");          // reaching this line is the failure
}
