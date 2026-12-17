#include "guest_test.h"

// APT:A AppletUtility, the utilities the game uses: 7 UnlockTransition with transitions 0x14,
// 1 and 0x10, 6 TryLockTransition with transition 1, and 4 SleepIfShellClosed with a 1-byte
// input 0. All answer result 0 and Applet Result 0; only TryLockTransition writes its output.
static uint32_t words[4];          // word-aligned; the input and output start 1 byte in,
static uint8_t* const in = (uint8_t*)words;          // as the game's input lies on its stack
static uint8_t* const out = (uint8_t*)(words + 2);   // at any alignment

static uint32_t utility(uint32_t apt, uint32_t id, uint32_t in_size, uint32_t value) {
  for (uint32_t i = 0; i < 4; ++i) in[1 + i] = (uint8_t)(value >> (8 * i));
  out[1] = 0xA5;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x004B00C2u;                               // AppletUtility
  cmd[1] = id;
  cmd[2] = in_size;
  cmd[3] = 1;                                         // output size
  cmd[4] = (in_size << 14) | 0x402;                   // input descriptor
  cmd[5] = (uint32_t)(in + 1);                        // unaligned
  cmd[0x40] = (1u << 14) | 2;                         // +0x100: output descriptor
  cmd[0x41] = (uint32_t)(out + 1);
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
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
  struct Regs g = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &g);
  CHECK(g.r[0] == 0);
  const uint32_t apt = cmd[3];

  CHECK(utility(apt, 7, 4, 0x14) == 0);               // UnlockTransition(0x14)
  CHECK(cmd[0] == 0x004B0080u);                       // 2 normal words, no translate words
  CHECK(cmd[1] == 0 && cmd[2] == 0);                  // result, Applet Result
  CHECK(out[1] == 0xA5);                              // void: no output written
  CHECK(in[1] == 0x14 && in[2] == 0);                 // the input is only read

  CHECK(utility(apt, 7, 4, 0x10) == 0);               // UnlockTransition(0x10)
  CHECK(cmd[0] == 0x004B0080u && cmd[1] == 0 && cmd[2] == 0);
  CHECK(out[1] == 0xA5);                              // void: no output written
  CHECK(in[1] == 0x10 && in[2] == 0);

  CHECK(utility(apt, 6, 4, 1) == 0);                  // TryLockTransition(1): true
  CHECK(cmd[0] == 0x004B0080u && cmd[1] == 0 && cmd[2] == 0);
  CHECK(out[1] == 1);                                 // the bool is the output byte

  CHECK(utility(apt, 4, 1, 0) == 0);                  // SleepIfShellClosed
  CHECK(utility(apt, 7, 4, 1) == 0);                  // UnlockTransition(1)
  CHECK(cmd[0] == 0x004B0080u && cmd[1] == 0 && cmd[2] == 0);
  CHECK(out[1] == 0xA5);
  PASS("apt_utility");
}
