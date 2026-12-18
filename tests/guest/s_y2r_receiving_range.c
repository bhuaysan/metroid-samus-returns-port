// expect-stop: y2r:u SetReceiving at 0x00000000, 0x300 bytes: not writable guest memory
#include "guest_test.h"
static uint32_t y2r_open(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A723279u; cmd[2] = 0x00000075u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return cmd[3];
}
void test_main(void) {   // SetReceiving checks its buffer is mapped writable guest memory
  const uint32_t y2r = y2r_open();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00180102u; cmd[1] = 0; cmd[2] = 0x300; cmd[3] = 0x180; cmd[4] = 0;
  cmd[5] = 0; cmd[6] = 0xFFFF8001u;
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_y2r_receiving_range");   // reaching this line is the failure
}
