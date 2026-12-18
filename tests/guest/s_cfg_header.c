// expect-stop: service cfg:u command 0x00010081
#include "cfg_guard_test.h"
void test_main(void) {   // the command number of GetConfigInfoBlk2 with one normal word fewer
  static uint8_t buffer[4];
  cfg_guard_send(cfg_guard_session(), 0x00010081u, 1, 0x00070001u, (1u << 4) | 12,
                 (uint32_t)buffer);
  PASS("s_cfg_header");   // reaching this line is the failure
}
