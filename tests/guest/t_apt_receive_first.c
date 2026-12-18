#include "guest_test.h"

// ReceiveParameter before Enable. Initialize (not Enable) leaves the start parameter waiting,
// so the command is answered before Enable is sent. Size 0x1000 is the largest the code
// accepts. Enable afterwards is still answered.
static uint8_t param[0x1000];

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
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  svc_call(0x32, &q);
  CHECK(q.r[0] == 0 && cmd[1] == 0);

  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 0x1000;   // ReceiveParameter, no Enable yet
  cmd[0x40] = (0x1000u << 14) | 2; cmd[0x41] = (uint32_t)param;
  struct Regs p = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &p);
  CHECK(p.r[0] == 0);
  CHECK(cmd[0] == 0x000D0104u && cmd[1] == 0);
  CHECK(cmd[2] == 0x101 && cmd[3] == 1 && cmd[4] == 0);

  cmd[0] = 0x00030040u; cmd[1] = 0;                   // Enable, after the parameter was taken
  struct Regs e = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &e);
  CHECK(e.r[0] == 0 && cmd[0] == 0x00030040u && cmd[1] == 0);
  PASS("apt_receive_first");
}
