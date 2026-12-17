// expect-stop: save path is not NUL-terminated
#include "save_test.h"
static const uint16_t path[3] = {'/', 'a', 'b'};
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  save_open_request(fs, archive, 4, 6, (6u << 14) | 2, (uint32_t)path, 1, 0);
  PASS("s_fs_save_open_unterminated");  // reaching this line is the failure
}
