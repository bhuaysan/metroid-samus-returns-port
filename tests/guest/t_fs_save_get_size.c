// save-planted: kept/one.bin first planted file
#include "save_test.h"

// FSFile GetSize (3dbrew "FSFile:GetSize", https://www.3dbrew.org/wiki/FSFile:GetSize): the game
// asks it of a save file it has just opened read-only (#304). The reply is the result and the
// u64 size: of a file from an earlier run, and of one as SetSize leaves it.
static uint32_t sv_open(uint32_t fs, uint32_t archive, uint32_t flags, const char* name) {
  static uint8_t path[64];
  sv_open_file(fs, archive, flags, 4, path, sv_utf16(path, 0, name));
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[3] != 0);
  return cmd[3];
}
static void check_size(uint32_t file, uint32_t want) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08040000u;
  cmd[1] = cmd[2] = cmd[3] = 0xA5A5A5A5u;
  sv_send(file);
  CHECK(cmd[0] == 0x080400C0u && cmd[1] == 0 && cmd[2] == want && cmd[3] == 0);
}

void test_main(void) {
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  check_size(sv_open(fs, archive, 1, "//kept/one.bin"), 19);   // the text and a line break
  const uint32_t file = sv_open(fs, archive, 6, "/new.bin");   // made: empty
  check_size(file, 0);                                         // Write|Create may ask too
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08050080u; cmd[1] = 0x14DC; cmd[2] = 0;           // SetSize
  sv_send(file);
  CHECK(cmd[1] == 0);
  check_size(file, 0x14DC);
  PASS("fs_save_get_size");
}
