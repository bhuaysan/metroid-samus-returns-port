// expect-stop: FSFile Write option 0x00000000
#include "save_test.h"
static uint8_t buf[4];
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t file = save_open_file(fs, archive, "/new.bin", 6);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030102u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4; cmd[4] = 0;
  cmd[5] = (4u << 4) | 0xA; cmd[6] = (uint32_t)buf;
  fs_send(file);
  PASS("s_fs_save_write_option");  // reaching this line is the failure
}
