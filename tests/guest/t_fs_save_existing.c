// save-planted: kept/one.bin first planted file
// save-planted: kept/two.bin the second
// save-planted: root.bin at the root
#include "save_test.h"

// A start from a save directory that is not empty (#304): the files save_dir.sh planted, each
// its text and a line break, open read-only through "//<dir>/<name>" and "/<dir>/<name>" alike
// and read back; a Write|Create open of one keeps it as it is. run.sh checks afterwards that
// the three host files are unchanged and nothing was added.
static uint8_t path[64];
static uint8_t back[64];

// Opens `name` with `flags`, reads `want` back when it is given, closes.
static void check(uint32_t fs, uint32_t archive, uint32_t flags, const char* name,
                  const char* want) {
  uint32_t* cmd = t_cmd();
  sv_open_file(fs, archive, flags, 4, path, sv_utf16(path, 0, name));
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t file = cmd[3];
  if (want != 0) {
    uint32_t n = 0;
    while (want[n] != 0) ++n;
    for (uint32_t i = 0; i < sizeof back; ++i) back[i] = 0xA5;
    cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = n; cmd[4] = (n << 4) | 0xC;
    cmd[5] = (uint32_t)back;
    sv_send(file);
    CHECK(cmd[0] == 0x08020080u && cmd[1] == 0 && cmd[2] == n);
    for (uint32_t i = 0; i < n; ++i) CHECK(back[i] == (uint8_t)want[i]);
    CHECK(back[n] == 0xA5);
  }
  cmd[0] = 0x08080000u;                               // Close, then CloseHandle
  sv_send(file);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);
  CHECK(h.r[0] == 0);
}

void test_main(void) {
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  check(fs, archive, 1, "//kept/one.bin", "first planted file\n");
  check(fs, archive, 1, "/kept/one.bin", "first planted file\n");
  check(fs, archive, 1, "//kept/two.bin", "the second\n");
  check(fs, archive, 1, "//root.bin", "at the root\n");
  check(fs, archive, 6, "//kept/two.bin", 0);        // exists: opened as it is
  check(fs, archive, 1, "/kept/two.bin", "the second\n");
  sv_close_archive(fs, archive);                      // nothing changed: no commit needed
  CHECK(t_cmd()[1] == 0);
  PASS("fs_save_existing");
}
