// expect-stop: OpenArchive SaveData path type 2 size 1
#include "save_test.h"
void test_main(void) {   // a BINARY path: the game sends EMPTY
  sv_open_archive(sv_session(), 4, 2);
  PASS("s_fs_save_archive_path");   // reaching this line is the failure
}
