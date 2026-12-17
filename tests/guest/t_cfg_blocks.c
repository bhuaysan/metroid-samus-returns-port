#include "cfg_test.h"

// cfg:u GetConfigInfoBlk2 of block 0x00050005, the stereo display settings (3dbrew
// "Config_Savegame", https://www.3dbrew.org/wiki/Config_Savegame, "Stereo Display Settings"):
// 0x20 bytes, the page's eight floats in order.
static const union {
  float f[8];
  uint32_t u[8];
} stereo = {{62.0f, 289.0f, 76.80f, 46.08f, 10.0f, 5.0f, 55.58f, 21.57f}};

void test_main(void) {
  static uint32_t display[10];
  const uint32_t cfg = cfg_session();
  uint32_t* cmd = t_cmd();
  for (int i = 0; i < 10; ++i) display[i] = 0xA5A5A5A5u;
  CHECK(cfg_get_block(cfg, 0x00050005u, 0x20, (uint32_t)&display[1]) == 0);
  CHECK(cmd[0] == 0x00010040u && cmd[1] == 0);
  for (int i = 0; i < 8; ++i) CHECK(display[1 + i] == stereo.u[i]);   // the page's values, in order
  CHECK(display[0] == 0xA5A5A5A5u && display[9] == 0xA5A5A5A5u);  // 0x20 bytes only
  PASS("cfg_blocks");
}
