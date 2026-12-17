#include "cfg_test.h"

// cfg:u GetConfigInfoBlk2 of block 0x00070001 (sound output mode, 3dbrew "Config_Savegame",
// https://www.3dbrew.org/wiki/Config_Savegame): open the service, read the one byte, close it,
// twice (the game opens cfg:u for each use). Stereo is 1.
void test_main(void) {
  static uint8_t buffer[4] = {0xA5, 0xA5, 0xA5, 0xA5};
  for (int use = 0; use < 2; ++use) {                 // the game opens cfg:u for each use
    const uint32_t cfg = cfg_session();
    CHECK(cfg != 0);
    uint32_t* cmd = t_cmd();
    buffer[1] = 0xA5;
    CHECK(cfg_get_block(cfg, 0x00070001u, 1, (uint32_t)&buffer[1]) == 0);   // unaligned
    CHECK(cmd[0] == 0x00010040u && cmd[1] == 0);      // header, result 0
    CHECK(buffer[1] == 1);                            // stereo
    CHECK(buffer[0] == 0xA5 && buffer[2] == 0xA5 && buffer[3] == 0xA5);     // one byte only
    struct Regs c = {{cfg, 0, 0, 0, 0, 0}};
    svc_call(0x23, &c);                               // CloseHandle, as the game does
    CHECK(c.r[0] == 0);
  }
  PASS("cfg");
}
