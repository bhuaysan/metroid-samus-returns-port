// expect-stop: AcquireRight flag 0x1 process 0xffff8001
#include "guest_test.h"
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707367u; cmd[2] = 0x7570473Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t gsp = cmd[3];
  cmd[0] = 0x00160042u; cmd[1] = 1; cmd[2] = 0; cmd[3] = 0xFFFF8001u;   // flag 1: not answered
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_gsp_acquire_flag");    // reaching this line is the failure
}
