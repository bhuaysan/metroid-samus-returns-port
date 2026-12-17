// expect-stop: ReceiveParameter AppID 0x00000301
#include "guest_test.h"
// ReceiveParameter with another AppID, size and descriptor otherwise valid.
static uint8_t param[16];
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize: leaves the start parameter
  svc_call(0x32, &q);
  cmd[0] = 0x000D0080u; cmd[1] = 0x301; cmd[2] = 16;  // ReceiveParameter, AppID 0x301
  cmd[0x40] = (16u << 14) | 2; cmd[0x41] = (uint32_t)param;
  struct Regs p = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &p);
  PASS("s_apt_receive_appid");   // reaching this line is the failure
}
