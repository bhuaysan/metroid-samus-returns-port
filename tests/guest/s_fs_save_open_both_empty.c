// expect-stop: OpenFile path character 4 of 9: 0x002f
#include "save_test.h"
void test_main(void) {   // the empty first component does not admit a second one
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "//d//file"));
  PASS("s_fs_save_open_both_empty");   // reaching this line is the failure
}
