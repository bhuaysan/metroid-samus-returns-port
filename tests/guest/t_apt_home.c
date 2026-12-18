#include "apt_test.h"

// The APT requests the game sends after a HOME notification, before JumpToHomeMenu, in its
// order (call sites in runtime/hle/ipc_apt.cpp): TryLockTransition 1 (true), IsRegistered 0x400
// (no) and the Home Menu 0x101 (yes), PrepareToJumpToHomeMenu, GetAppletManInfo POS_NONE (Home
// Menu AppID 0x101), SendParameter to the Home Menu, whose answer (command 3 COMMAND_RESPONSE)
// comes with the resume event and is glanced, then received; SendCaptureBufferInfo of 0x20
// bytes.
static uint8_t param[0x1000], info[0x20], request[0x20];

static uint32_t apt;
static uint32_t send(void) {
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
static void parameter(uint32_t header) {             // ReceiveParameter or GlanceParameter
  uint32_t* cmd = t_cmd();
  cmd[0] = header; cmd[1] = 0x300; cmd[2] = 0x1000;
  cmd[0x40] = (0x1000u << 14) | 2; cmd[0x41] = (uint32_t)param;
  CHECK(send() == 0 && cmd[1] == 0);
}

void test_main(void) {
  apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  CHECK(send() == 0 && cmd[1] == 0);
  const uint32_t resume = cmd[4];
  parameter(0x000D0080u);                             // the start parameter
  CHECK(cmd[3] == 1);

  static const uint32_t one = 1;
  apt_utility(apt, 6, 4, 1, (4u << 14) | 0x402, (uint32_t)&one, (1u << 14) | 2);
  CHECK(cmd[0] == 0x004B0080u && cmd[1] == 0 && cmd[2] == 0);
  CHECK(cmd[0x41] != 0);
  CHECK(*(volatile uint8_t*)cmd[0x41] == 1);          // TryLockTransition: true

  cmd[0] = 0x00090040u; cmd[1] = 0x400;               // IsRegistered
  CHECK(send() == 0 && cmd[0] == 0x00090080u && cmd[1] == 0 && cmd[2] == 0);
  cmd[0] = 0x00090040u; cmd[1] = 0x101;
  CHECK(send() == 0 && cmd[1] == 0 && cmd[2] == 1);

  cmd[0] = 0x002B0000u;                               // PrepareToJumpToHomeMenu
  CHECK(send() == 0 && cmd[0] == 0x002B0040u && cmd[1] == 0);

  cmd[0] = 0x00050040u; cmd[1] = 0xFF;                // GetAppletManInfo POS_NONE
  CHECK(send() == 0 && cmd[0] == 0x00050140u && cmd[1] == 0);
  CHECK(cmd[2] == 0 && cmd[3] == 0x300 && cmd[4] == 0x101 && cmd[5] == 0x300);

  struct Regs c = {{resume, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);                                 // ClearEvent: signalled since Initialize
  cmd[0] = 0x000C0104u; cmd[1] = 0x300; cmd[2] = 0x101; cmd[3] = 0x10; cmd[4] = 0x20;
  cmd[5] = 0; cmd[6] = 0; cmd[7] = (0x20u << 14) | 2; cmd[8] = (uint32_t)request;
  CHECK(send() == 0 && cmd[0] == 0x000C0040u && cmd[1] == 0);   // SendParameter
  struct Regs z = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &z);                                 // CreateEvent, signalled next
  struct Regs s = {{z.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);
  uint32_t h[2] = {resume, z.r[1]};
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)h, 2, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  CHECK(w.r[0] == 0 && w.r[1] == 0);                  // the resume event was signalled

  parameter(0x000E0080u);                             // GlanceParameter: kept
  CHECK(cmd[0] == 0x000E0104u && cmd[2] == 0x101 && cmd[3] == 3 && cmd[4] == 0 && cmd[5] == 0);
  parameter(0x000D0080u);                             // ReceiveParameter: taken
  CHECK(cmd[0] == 0x000D0104u && cmd[2] == 0x101 && cmd[3] == 3 && cmd[5] == 0x10);

  cmd[0] = 0x00400042u; cmd[1] = 0x20; cmd[2] = (0x20u << 14) | 2; cmd[3] = (uint32_t)info;
  CHECK(send() == 0 && cmd[0] == 0x00400040u && cmd[1] == 0);   // SendCaptureBufferInfo

  // JumpToHomeMenu, no parameters. The Home Menu shows and returns at once: its wake-up,
  // COMMAND_WAKEUP_BY_PAUSE (11) from 0x101, comes with the resume event (ASSUMPTION in
  // ipc_apt.cpp).
  struct Regs c2 = {{resume, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c2);                                // ClearEvent: the resume event
  CHECK(c2.r[0] == 0);
  cmd[0] = 0x002C0044u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0; cmd[4] = 2; cmd[5] = 0;
  CHECK(send() == 0 && cmd[0] == 0x002C0040u && cmd[1] == 0);
  struct Regs s2 = {{z.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x18, &s2);                                // the side event again
  CHECK(s2.r[0] == 0);
  w.r[0] = 0xFFFFFFFFu; w.r[1] = (uint32_t)h; w.r[2] = 2; w.r[3] = 0; w.r[4] = 0xFFFFFFFFu;
  svc_call(0x25, &w);
  CHECK(w.r[0] == 0 && w.r[1] == 0);                  // the resume event was signalled
  parameter(0x000D0080u);
  CHECK(cmd[0] == 0x000D0104u && cmd[2] == 0x101 && cmd[3] == 11 && cmd[4] == 0);
  PASS("apt_home");
}
