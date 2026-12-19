// expect-stop: CloseArchive 0x1: uncommitted changes
#include "save_test.h"
#include "transfer_test.h"
#include "vblank_test.h"

// Savestates: fs:USER's archive-changed flag is in the state. Open /probe.bin with
// Write|Create (marks the archive changed), wait for VBlank frame 1 so a --state-save-at 1
// save holds the flag, then CloseArchive the last archive: the uninterrupted run and a run
// loaded from that state both stop on the uncommitted change.
static uint8_t path[32];

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  const uint32_t path_bytes = sv_utf16(path, 0, "/probe.bin");
  sv_open_file(fs, archive, 6, 4, path, path_bytes);
  CHECK(t_cmd()[0] == 0x08020042u && t_cmd()[1] == 0 && t_cmd()[3] != 0);
  CHECK(vb_wait(vb_done) == 0);                       // pair 1; the save point is before HID
  sv_close_archive(fs, archive);
  PASS("state_fs_changed");                           // reaching this line is the failure
  t_exit();
}
