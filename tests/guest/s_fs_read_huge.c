// expect-stop: FSFile Read descriptor 0x0000000c for 0x10000000 bytes
#include "fs_test.h"
static const uint32_t path[3] = {0, 0, 0};
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u; cmd[1] = 0; cmd[2] = 3; cmd[3] = 1; cmd[4] = 1; cmd[5] = 2; cmd[6] = 12;
  cmd[7] = 1; cmd[8] = 0; cmd[9] = 0x4802; cmd[10] = (uint32_t)path; cmd[11] = 0x30002;
  cmd[12] = (uint32_t)path;
  fs_send(fs);
  const uint32_t file = cmd[3];
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0x10000000u; cmd[4] = 0xC;
  cmd[5] = (uint32_t)path;   // (size << 4) | 0xC wraps to 0xC, so only the size cap catches it
  fs_send(file);
  PASS("s_fs_read_huge");  // reaching this line is the failure
}
