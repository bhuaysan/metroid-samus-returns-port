// expect-stop: OpenArchive archive 0x00000003
#include "save_test.h"
void test_main(void) {   // archive 0x3 SelfNCCH: only SaveData is answered
  sv_open_archive(sv_session(), 3, 1);
  PASS("s_fs_save_archive_id");   // reaching this line is the failure
}
