// expect-stop: GetConfigInfoBlk2 block 0x00070001 size 0x4 descriptor 0x0000004c
#include "cfg_test.h"
void test_main(void) {   // the right block with a size that is not the block's
  static uint8_t buffer[4];
  cfg_get_block(cfg_session(), 0x00070001u, 4, (uint32_t)buffer);
  PASS("s_cfg_size");   // reaching this line is the failure
}
