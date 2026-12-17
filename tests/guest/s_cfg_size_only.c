// expect-stop: GetConfigInfoBlk2 block 0x00070001 size 0x4 descriptor 0x0000001c
#include "cfg_guard_test.h"
void test_main(void) {   // size 4 with the descriptor of size 1, 0x1C: only the size is wrong
  static uint8_t buffer[4];
  cfg_guard_send(cfg_guard_session(), 0x00010082u, 4, 0x00070001u, (1u << 4) | 12,
                 (uint32_t)buffer);
  PASS("s_cfg_size_only");   // reaching this line is the failure
}
