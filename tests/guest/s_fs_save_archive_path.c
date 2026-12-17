// expect-stop: OpenArchive archive path type 2 size 1
#include "save_test.h"
static const uint16_t empty[1] = {0};
void test_main(void) {
  const uint32_t fs = save_start();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080C00C2u; cmd[1] = 4; cmd[2] = 2; cmd[3] = 1; cmd[4] = (1u << 14) | 2;
  cmd[5] = (uint32_t)empty;  // BINARY, not the EMPTY archive path
  fs_send(fs);
  PASS("s_fs_save_archive_path");  // reaching this line is the failure
}
