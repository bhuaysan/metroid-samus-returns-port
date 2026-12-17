// expect-stop: save path at 0x00000010, 0x6 bytes: not guest memory
#include "save_test.h"
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  save_open_request(fs, archive, 4, 6, (6u << 14) | 2, 0x10, 1, 0);
  PASS("s_fs_save_open_badptr");  // reaching this line is the failure
}
