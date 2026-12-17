// Helpers for tests of the SaveData archive of fs:USER. Request and reply layouts:
// 3dbrew "FS:OpenArchive" (https://www.3dbrew.org/wiki/FS:OpenArchive), "FS:CloseArchive"
// (https://www.3dbrew.org/wiki/FS:CloseArchive), "FS:OpenFile"
// (https://www.3dbrew.org/wiki/FS:OpenFile), "FS:DeleteFile"
// (https://www.3dbrew.org/wiki/FS:DeleteFile), "FS:ControlArchive"
// (https://www.3dbrew.org/wiki/FS:ControlArchive), "FSFile:Read"
// (https://www.3dbrew.org/wiki/FSFile:Read), "FSFile:Write"
// (https://www.3dbrew.org/wiki/FSFile:Write), "FSFile:SetSize"
// (https://www.3dbrew.org/wiki/FSFile:SetSize) and "FSFile:Close"
// (https://www.3dbrew.org/wiki/FSFile:Close). Header only; every function is static inline.
#ifndef TESTS_GUEST_SAVE_TEST_H
#define TESTS_GUEST_SAVE_TEST_H

#include "fs_test.h"

static inline uint32_t sv_session(void) { return fs_session(); }
static inline void sv_send(uint32_t session) { fs_send(session); }

// OpenArchive as the game sends it, of an archive and a path type: a 1-byte path.
static inline void sv_open_archive(uint32_t fs, uint32_t id, uint32_t type) {
  static const uint8_t empty[1] = {0};
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080C00C2u; cmd[1] = id; cmd[2] = type; cmd[3] = 1; cmd[4] = 0x4002;
  cmd[5] = (uint32_t)empty;
  sv_send(fs);
}

static inline void sv_close_archive(uint32_t fs, uint32_t handle) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080E0080u; cmd[1] = handle; cmd[2] = 0;
  sv_send(fs);
}

// OpenFile in archive `handle` with open flags, of a path type and `bytes` bytes at `path`.
static inline void sv_open_file(uint32_t fs, uint32_t handle, uint32_t flags, uint32_t type,
                                const void* path, uint32_t bytes) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080201C2u; cmd[1] = 0; cmd[2] = handle; cmd[3] = 0; cmd[4] = type; cmd[5] = bytes;
  cmd[6] = flags; cmd[7] = 0; cmd[8] = (bytes << 14) | 2; cmd[9] = (uint32_t)path;
  sv_send(fs);
}

// A UTF16 path from ASCII text, written from byte `at` of `out` on (at may be odd).
static inline uint32_t sv_utf16(uint8_t* out, uint32_t at, const char* text) {
  uint32_t n = 0;
  do {
    out[at + 2 * n] = (uint8_t)text[n];
    out[at + 2 * n + 1] = 0;
  } while (text[n++] != 0);
  return 2 * n;                                       // bytes, with the terminator
}

// The archive of the game's requests: OpenArchive(SaveData, EMPTY), its handle.
static inline uint32_t sv_save_archive(uint32_t fs) {
  sv_open_archive(fs, 4, 1);
  CHECK(t_cmd()[0] == 0x080C00C0u && t_cmd()[1] == 0 && t_cmd()[2] != 0 && t_cmd()[3] == 0);
  return t_cmd()[2];
}

#endif  // TESTS_GUEST_SAVE_TEST_H
