// expect-stop: y2r:u SetInputFormat 5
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
void test_main(void) {   // InputFormat is 0-4 (3dbrew "Camera Services", section y2r:u)
  const uint32_t y2r = y2r_open();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u; cmd[1] = 5;
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_y2r_input_format");   // reaching this line is the failure
}
