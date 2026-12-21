#include "cfg_test.h"

// cfg:u GetConfigInfoBlk2 of block 0x000A0002 (language): one byte, its header and result,
// and the neighboring bytes untouched. run-one.sh runs it with --title eur (the default
// English byte); tests/guest/run.sh checks --language's selection through the same program.
void test_main(void) {
  static uint8_t language[4] = {0xA5, 0xA5, 0xA5, 0xA5};
  const uint32_t cfg = cfg_session();
  uint32_t* cmd = t_cmd();
  CHECK(cfg_get_block(cfg, 0x000A0002u, 1, (uint32_t)&language[1]) == 0);
  CHECK(cmd[0] == 0x00010040u && cmd[1] == 0);
  CHECK(language[1] <= 9);
  CHECK(language[0] == 0xA5 && language[2] == 0xA5 && language[3] == 0xA5);
  static char line[] = "cfg_language ?";
  line[13] = (char)('0' + language[1]);
  t_print(line);
  PASS("cfg_language");
}
