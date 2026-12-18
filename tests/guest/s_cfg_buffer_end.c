// expect-stop: GetConfigInfoBlk2 buffer 0x30000ff0
#include "cfg_test.h"
void test_main(void) {   // 0x20 bytes from 0x10 before the end of the committed linear page
  struct Regs l = {{0x10003, 0, 0, 0x1000, 3, 0}};      // ControlMemory: commit linear
  svc_call(0x01, &l);
  cfg_get_block(cfg_session(), 0x00050005u, 0x20, 0x30000FF0u);
  PASS("s_cfg_buffer_end");   // reaching this line is the failure
}
