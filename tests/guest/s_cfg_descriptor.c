// expect-stop: GetConfigInfoBlk2 block 0x000a0002 size 0x1 descriptor 0x0000002c
#include "cfg_test.h"
void test_main(void) {   // the language block and its size, but a descriptor for 2 bytes
  static uint8_t buffer[4];
  const uint32_t cfg = cfg_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010082u; cmd[1] = 1; cmd[2] = 0x000A0002u; cmd[3] = (2 << 4) | 12;
  cmd[4] = (uint32_t)buffer;
  cfg_send(cfg);
  PASS("s_cfg_descriptor");   // reaching this line is the failure
}
