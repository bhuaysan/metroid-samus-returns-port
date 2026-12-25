// expect-stop: FormatSaveData /out is not a regular file or directory
// save-planted: kept/one.bin first planted file
// save-planted: root.bin at the root
// save-outlink: out
#include "save_test.h"
void test_main(void) {   // a link to a directory outside the save: not followed, nothing deleted
  sv_format(sv_session(), 4);
  PASS("s_fs_format_link");   // reaching this line is the failure
}
