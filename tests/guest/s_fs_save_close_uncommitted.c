// expect-stop: CloseArchive 0x2: uncommitted changes
#include "save_test.h"
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t first = save_open_archive(fs);
  const uint64_t second = save_open_archive(fs);
  const uint32_t file = save_open_file(fs, first, "/new.bin", 6);
  save_close_file(file);
  save_close_archive(fs, first);  // not the last handle: still open
  save_close_archive_request(fs, second);
  PASS("s_fs_save_close_uncommitted");  // reaching this line is the failure
}
