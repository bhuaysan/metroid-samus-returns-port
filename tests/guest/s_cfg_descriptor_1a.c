// expect-stop: GetConfigInfoBlk2 block 0x00070001 size 0x1 descriptor 0x0000001a
#include "cfg_guard_test.h"
void test_main(void) {   // size and block are right; the descriptor is 0x1A, not 0x1C
  static uint8_t buffer[4];
  cfg_guard_send(cfg_guard_session(), 0x00010082u, 1, 0x00070001u, (1u << 4) | 10,
                 (uint32_t)buffer);
  PASS("s_cfg_descriptor_1a");   // reaching this line is the failure
}
