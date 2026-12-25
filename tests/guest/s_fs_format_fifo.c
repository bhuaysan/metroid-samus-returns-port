// expect-stop: FormatSaveData /fifo.bin is not a regular file or directory
// save-fifo: fifo.bin
#include "save_test.h"
void test_main(void) {
  sv_format(sv_session(), 4);
  PASS("s_fs_format_fifo");   // reaching this line is the failure
}
