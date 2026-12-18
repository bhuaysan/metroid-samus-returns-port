// expect-stop: cfg:u GetConfigInfoBlk2 language: image
#include "cfg_test.h"
void test_main(void) {   // a synthetic image has no title row: no guessed language
  static uint8_t buffer[4];
  cfg_get_block(cfg_session(), 0x000A0002u, 1, (uint32_t)buffer);
  PASS("s_cfg_language_none");   // reaching this line is the failure
}
