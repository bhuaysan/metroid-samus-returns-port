#include "guest_test.h"

// APT:A Enable, NotifyToWait and ReceiveParameter, in the game's order. The start parameter
// Initialize leaves waiting is command 1 COMMAND_WAKEUP from the Home Menu (0x101), without data
// or handle; ReceiveParameter returns it once.
static uint8_t param[16];          // the caller's static buffer; the game's is unaligned too

static uint32_t send(uint32_t session) {              // svc 0x32 SendSyncRequest
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  CHECK(c.r[0] == 0);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;                               // GetServiceHandle("APT:A")
  cmd[1] = 0x3A545041u;
  cmd[2] = 0x00000041u;
  cmd[3] = 5;
  cmd[4] = 0;
  CHECK(send(c.r[1]) == 0);
  const uint32_t apt = cmd[3];

  cmd[0] = 0x00020080u;                               // Initialize: AppID 0x300, POS_APP
  cmd[1] = 0x300;
  cmd[2] = 0;
  CHECK(send(apt) == 0 && cmd[1] == 0);

  cmd[0] = 0x00030040u;                               // Enable, AppletAttr 0
  cmd[1] = 0;
  CHECK(send(apt) == 0);
  CHECK(cmd[0] == 0x00030040u && cmd[1] == 0);        // header, result

  cmd[0] = 0x00430040u;                               // NotifyToWait, AppID 0x300
  cmd[1] = 0x300;
  CHECK(send(apt) == 0);
  CHECK(cmd[0] == 0x00430040u && cmd[1] == 0);

  for (uint32_t i = 0; i < sizeof param; ++i) param[i] = 0xA5;
  cmd[0] = 0x000E0080u;                               // GlanceParameter: keeps the parameter
  cmd[1] = 0x300;                                     // AppID
  cmd[2] = 16;                                        // parameter size the caller takes
  cmd[0x40] = (16u << 14) | 2;                        // +0x100: static buffer descriptor
  cmd[0x41] = (uint32_t)(param + 1);                  // unaligned, as the game's
  CHECK(send(apt) == 0);
  CHECK(cmd[0] == 0x000E0104u && cmd[1] == 0);
  CHECK(cmd[2] == 0x101 && cmd[3] == 1);
  CHECK(cmd[4] == 0 && cmd[5] == 0 && cmd[6] == 0);
  CHECK(cmd[7] == 2 && cmd[8] == (uint32_t)(param + 1));
  CHECK(param[0] == 0xA5 && param[1] == 0xA5 && param[15] == 0xA5);

  cmd[0] = 0x000D0080u;                               // ReceiveParameter: clears it
  cmd[1] = 0x300;                                     // AppID
  cmd[2] = 16;                                        // parameter size the caller takes
  cmd[0x40] = (16u << 14) | 2;                        // +0x100: static buffer descriptor
  cmd[0x41] = (uint32_t)(param + 1);                  // unaligned, as the game's
  CHECK(send(apt) == 0);
  CHECK(cmd[0] == 0x000D0104u && cmd[1] == 0);        // header (the page), result
  CHECK(cmd[2] == 0x101 && cmd[3] == 1);              // sender Home Menu, COMMAND_WAKEUP
  CHECK(cmd[4] == 0);                                 // no data
  CHECK(cmd[5] == 0x10 && cmd[6] == 0);               // move descriptor, no handle
  CHECK(cmd[7] == 2 && cmd[8] == (uint32_t)(param + 1));
  CHECK(param[0] == 0xA5 && param[1] == 0xA5 && param[15] == 0xA5);   // nothing copied
  PASS("apt_enable");
}
