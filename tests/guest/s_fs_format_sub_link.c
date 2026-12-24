// expect-stop: FormatSaveData /kept/out is not a regular file or directory
// save-planted: kept/one.bin first planted file
// save-planted: root.bin at the root
// save-outlink: kept/out
#include "save_test.h"
void test_main(void) {   // the same link one directory down
  sv_format(sv_session(), 4);
  PASS("s_fs_format_sub_link");   // reaching this line is the failure
}
