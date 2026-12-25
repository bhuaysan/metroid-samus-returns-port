// expect-stop: FormatSaveData /a/b: directory inside a sub-directory
// save-planted: a/b/deep.bin not made by the port
#include "save_test.h"
void test_main(void) {   // two directory levels, which the port never makes
  sv_format(sv_session(), 4);
  PASS("s_fs_format_deep");   // reaching this line is the failure
}
