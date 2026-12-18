// expect-stop: GetConfigInfoBlk2 block 0x00050005 size 0x1c descriptor 0x000001cc
#include "cfg_test.h"
void test_main(void) {   // the stereo display block with a size that is not the block's 0x20
  static uint32_t buffer[8];
  cfg_get_block(cfg_session(), 0x00050005u, 0x1C, (uint32_t)buffer);
  PASS("s_cfg_stereo_size");   // reaching this line is the failure
}
