// expect-stop: is not a file
// save-fifo: fifo.bin
#include "save_test.h"
void test_main(void) {   // a host FIFO, savedata/fifo.bin: does not block
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "/fifo.bin"));
  PASS("s_fs_save_open_fifo");   // reaching this line is the failure
}
