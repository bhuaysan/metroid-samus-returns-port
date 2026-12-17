// expect-stop: GetConfigInfoBlk2 block 0x000b0000 size 0x4 descriptor 0x0000004c
#include "cfg_test.h"
void test_main(void) {   // CountryInfo: on the page, not answered here
  static uint8_t buffer[4];
  cfg_get_block(cfg_session(), 0x000B0000u, 4, (uint32_t)buffer);
  PASS("s_cfg_block");   // reaching this line is the failure
}
