// expect-stop: FSFile SetSize 0x100001: above 0x100000
#include "save_test.h"
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t file = save_open_file(fs, archive, "/new.bin", 6);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08050080u; cmd[1] = 0x100001; cmd[2] = 0;
  fs_send(file);
  PASS("s_fs_save_setsize_huge");  // reaching this line is the failure
}
