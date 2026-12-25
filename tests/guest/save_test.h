// Helpers for tests of the SaveData archive of fs:USER. Request and reply layouts:
// 3dbrew "FS:OpenArchive" (https://www.3dbrew.org/wiki/FS:OpenArchive), "FS:CloseArchive"
// (https://www.3dbrew.org/wiki/FS:CloseArchive), "FS:CreateDirectory"
// (https://www.3dbrew.org/wiki/FS:CreateDirectory), "FS:OpenFile"
// (https://www.3dbrew.org/wiki/FS:OpenFile), "FS:DeleteFile"
// (https://www.3dbrew.org/wiki/FS:DeleteFile), "FS:DeleteDirectory"
// (https://www.3dbrew.org/wiki/FS:DeleteDirectory), "FS:FormatSaveData"
// (https://www.3dbrew.org/wiki/FS:FormatSaveData), "FS:ControlArchive"
// (https://www.3dbrew.org/wiki/FS:ControlArchive), "FSFile:Read"
// (https://www.3dbrew.org/wiki/FSFile:Read), "FSFile:Write"
// (https://www.3dbrew.org/wiki/FSFile:Write), "FSFile:SetSize"
// (https://www.3dbrew.org/wiki/FSFile:SetSize), "FSFile:Close"
// (https://www.3dbrew.org/wiki/FSFile:Close), "FS:OpenDirectory"
// (https://www.3dbrew.org/wiki/FS:OpenDirectory), "FSDir:Read"
// (https://www.3dbrew.org/wiki/FSDir:Read) and "FSDir:Close"
// (https://www.3dbrew.org/wiki/FSDir:Close). Header only; every function is static inline.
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

// OpenDirectory in archive `handle`, of a path type and `bytes` bytes at `path`, with the
// page's `(PathSize << 14) | 2` descriptor.
static inline void sv_open_dir(uint32_t fs, uint32_t archive, uint32_t type,
                               const void* path, uint32_t bytes) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080B0102u; cmd[1] = archive; cmd[2] = 0; cmd[3] = type; cmd[4] = bytes;
  cmd[5] = (bytes << 14) | 2; cmd[6] = (uint32_t)path;
  sv_send(fs);
}

// CreateDirectory in archive `handle`, of a path type and `bytes` bytes at `path`, with
// attributes and the page's `(PathSize << 14) | 2` descriptor.
static inline void sv_create_dir(uint32_t fs, uint32_t handle, uint32_t attrs, uint32_t type,
                                 const void* path, uint32_t bytes) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08090182u; cmd[1] = 0; cmd[2] = handle; cmd[3] = 0; cmd[4] = type; cmd[5] = bytes;
  cmd[6] = attrs; cmd[7] = (bytes << 14) | 2; cmd[8] = (uint32_t)path;
  sv_send(fs);
}

// DeleteDirectory in archive `handle`, of a UTF16 path of `bytes` bytes.
static inline void sv_delete_dir(uint32_t fs, uint32_t handle, const void* path, uint32_t bytes) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08060142u; cmd[1] = 0; cmd[2] = handle; cmd[3] = 0; cmd[4] = 4; cmd[5] = bytes;
  cmd[6] = (bytes << 14) | 2; cmd[7] = (uint32_t)path;
  sv_send(fs);
}

// FormatSaveData of archive `id` with the EMPTY path, as the game sends it: block size 0x200,
// 8 directories, 0x40 files, bucket counts 9 and 0x43, duplicate flag 0.
static inline void sv_format(uint32_t fs, uint32_t id) {
  static const uint8_t empty[4] = {0};
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x084C0242u; cmd[1] = id; cmd[2] = 1; cmd[3] = 1; cmd[4] = 0x200; cmd[5] = 8;
  cmd[6] = 0x40; cmd[7] = 9; cmd[8] = 0x43; cmd[9] = 0xABCDEF00u; cmd[10] = 0x4002;
  cmd[11] = (uint32_t)empty;
  sv_send(fs);
}

// FSDir Read of `count` entries into `out`, with the descriptor of the page's write-only
// `count * 0x228` byte buffer; this title's wrapper builds it as
// `((Entry Count * 0x228) << 4) | 0xC` (docs/titles/msr.md, section 13).
static inline void sv_dir_read(uint32_t dir, uint32_t count, void* out) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08010042u; cmd[1] = count;
  cmd[2] = ((count * 0x228u) << 4) | 0xCu;
  cmd[3] = (uint32_t)out;
  sv_send(dir);
}

// FSDir Close.
static inline void sv_dir_close(uint32_t dir) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08020000u;
  sv_send(dir);
}

#endif  // TESTS_GUEST_SAVE_TEST_H
