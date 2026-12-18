// expect-stop: y2r:u StartConversion without SetInputFormat
#include "guest_test.h"
void test_main(void) {   // StartConversion converts only what the Set* commands have named
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A723279u; cmd[2] = 0x00000075u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t y2r = cmd[3];
  cmd[0] = 0x00260000u;                               // StartConversion, nothing set
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_y2r_start_unset");   // reaching this line is the failure
}
