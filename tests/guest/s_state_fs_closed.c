// expect-stop: CloseArchive 0x2: uncommitted changes
#include "save_test.h"
#include "transfer_test.h"
#include "vblank_test.h"

// Savestates: fs:USER's archive-changed flag survives while no archive is open. Open
// /closed.bin with Write|Create, commit once so the last CloseArchive is allowed, close the
// archive while keeping the file handle open, then SetSize that open file: the change is pending
// with every archive closed. Wait for VBlank frame 1 so a --state-save-at 1 save holds that state,
// then open another archive and close it without committing: the uninterrupted run and a run
// loaded from the state both stop on the uncommitted change.
static uint8_t path[32];

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t fs = sv_session();
  uint32_t archive = sv_save_archive(fs);
  const uint32_t path_bytes = sv_utf16(path, 0, "/closed.bin");
  sv_open_file(fs, archive, 6, 4, path, path_bytes);
  CHECK(t_cmd()[0] == 0x08020042u && t_cmd()[1] == 0 && t_cmd()[3] != 0);
  const uint32_t file = t_cmd()[3];
  static volatile uint8_t in = 0, out = 0;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                        // ControlArchive: commit
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, archive);                      // last archive closed, no change yet
  CHECK(cmd[1] == 0);
  cmd = t_cmd();
  cmd[0] = 0x08050080u; cmd[1] = 0x10; cmd[2] = 0;   // SetSize: marks the change, no archive open
  sv_send(file);
  CHECK(cmd[1] == 0);
  CHECK(vb_wait(vb_done) == 0);                       // pair 1; the save point is before HID
  archive = sv_save_archive(fs);                      // handle 2
  sv_close_archive(fs, archive);                      // flag survived: stops
  PASS("state_fs_closed");                            // reaching this line is the failure
  t_exit();
}
