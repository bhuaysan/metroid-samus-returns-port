// expect-stop: ReceiveParameter with no parameter
#include "guest_test.h"
static void receive(uint32_t apt, uint32_t* cmd) {
  static uint8_t param[16];
  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 16;  // ReceiveParameter
  cmd[0x40] = (16u << 14) | 2; cmd[0x41] = (uint32_t)param;
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
}
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize: leaves the start parameter
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  receive(apt, cmd);                                   // takes it
  receive(apt, cmd);                                   // nothing is waiting any more
  PASS("s_apt_receive_twice");   // reaching this line is the failure
}
