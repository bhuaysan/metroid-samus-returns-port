// expect-stop: AppletUtility 7 value 0x00000002
#include "guest_test.h"
static uint32_t transition = 2;    // the game unlocks 0x14, 1 and 0x10 only
static uint8_t out[1];
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x004B00C2u; cmd[1] = 7; cmd[2] = 4; cmd[3] = 1;   // UnlockTransition(2)
  cmd[4] = (4u << 14) | 0x402; cmd[5] = (uint32_t)&transition;
  cmd[0x40] = (1u << 14) | 2; cmd[0x41] = (uint32_t)out;
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_utility_transition");   // reaching this line is the failure
}
