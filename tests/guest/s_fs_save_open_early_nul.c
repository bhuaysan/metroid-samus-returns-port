// expect-stop: OpenFile path character 9 of 11: 0x0000
#include "save_test.h"
void test_main(void) {   // a NUL before the final UTF16 unit
  static const uint16_t path[12] = {'/', 's', 'a', 'v', 'e', '.', 'b', 'i', 'n', 0, 'X', 0};
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, 24);
  PASS("s_fs_save_open_early_nul");   // reaching this line is the failure
}
