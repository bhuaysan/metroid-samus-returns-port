// expect-stop: GetConfigInfoBlk2 buffer 0x10000000
#include "cfg_guard_test.h"
void test_main(void) {   // the first byte past the stack: zero bytes would be "inside"
  cfg_guard_send(cfg_guard_session(), 0x00010082u, 1, 0x00070001u, (1u << 4) | 12, 0x10000000u);
  PASS("s_cfg_buffer_past_stack");   // reaching this line is the failure
}
