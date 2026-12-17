#include "cfg_test.h"

// cfg:u GetConfigInfoBlk2 of block 0x00130000 (3dbrew "Config_Savegame",
// https://www.3dbrew.org/wiki/Config_Savegame): 4 bytes, all zero for debug mode off.
void test_main(void) {
  static uint8_t buffer[6];
  for (int i = 0; i < 6; ++i) buffer[i] = 0xA5;
  const uint32_t cfg = cfg_session();
  uint32_t* cmd = t_cmd();
  CHECK(cfg_get_block(cfg, 0x00130000u, 4, (uint32_t)&buffer[1]) == 0);   // unaligned
  CHECK(cmd[0] == 0x00010040u && cmd[1] == 0);      // header, result 0
  for (int i = 0; i < 4; ++i) CHECK(buffer[1 + i] == 0);
  CHECK(buffer[0] == 0xA5 && buffer[5] == 0xA5);    // four bytes only
  PASS("cfg_debug");
}
