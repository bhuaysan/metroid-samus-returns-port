#include "apt_test.h"

// GetTargetPlatform replies with two normal words: result 0 and target platform 0 (Old 3DS).
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x01010000u;
  cmd[1] = 0xDEADBEEFu;
  cmd[2] = 0xDEADBEEFu;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0);
  CHECK(cmd[0] == 0x01010080u);                       // 2 normal words, no translate words
  CHECK(cmd[1] == 0);                                 // result
  CHECK(cmd[2] == 0);                                 // Old 3DS
  PASS("apt_target_platform");
}
