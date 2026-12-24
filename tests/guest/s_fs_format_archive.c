// expect-stop: FormatSaveData archive 0x567890b2
// save-file: guest save data
#include "save_test.h"
void test_main(void) {   // the other archive id the page names: not answered
  sv_format(sv_session(), 0x567890B2u);
  PASS("s_fs_format_archive");   // reaching this line is the failure
}
