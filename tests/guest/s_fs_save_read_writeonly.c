// expect-stop: file command 0x080200c2 on a file opened with flags 0x6
#include "save_test.h"
static uint8_t buf[4];
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t file = save_open_file(fs, archive, "/new.bin", 6);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4; cmd[4] = 0x4C;
  cmd[5] = (uint32_t)buf;
  fs_send(file);
  PASS("s_fs_save_read_writeonly");  // reaching this line is the failure
}
