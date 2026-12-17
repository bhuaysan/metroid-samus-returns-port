// expect-stop: GetConfigInfoBlk2 buffer 0x00000010
#include "cfg_test.h"
void test_main(void) {   // an output buffer outside guest memory
  cfg_get_block(cfg_session(), 0x00070001u, 1, 0x10);
  PASS("s_cfg_buffer");   // reaching this line is the failure
}
