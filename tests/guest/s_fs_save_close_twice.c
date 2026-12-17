// expect-stop: CloseArchive 0x1: not open
#include "save_test.h"
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  save_close_archive(fs, archive);
  save_close_archive_request(fs, archive);
  PASS("s_fs_save_close_twice");  // reaching this line is the failure
}
