// expect-stop: GetConfigInfoBlk2 block 0x00130000 size 0x1 descriptor 0x0000001c
#include "cfg_test.h"
void test_main(void) {   // block 0x00130000 is 4 bytes, not 1
  static uint8_t buffer[4];
  cfg_get_block(cfg_session(), 0x00130000u, 1, (uint32_t)buffer);
  PASS("s_cfg_debug_size");   // reaching this line is the failure
}
