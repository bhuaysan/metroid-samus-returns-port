// expect-stop: cfg:u SecureInfoGetRegion: image
#include "cfg_test.h"
void test_main(void) {   // a synthetic image has no title row: no guessed region
  const uint32_t cfg = cfg_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020000u; cmd[1] = 0xA5A5A5A5u; cmd[2] = 0xA5A5A5A5u; cmd[3] = 0xA5A5A5A5u;
  cfg_send(cfg);
  PASS("s_cfg_region_none");   // reaching this line is the failure
}
