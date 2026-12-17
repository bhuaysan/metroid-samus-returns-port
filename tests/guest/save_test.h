// Helpers for tests of the SaveData archive of fs:USER. Request and reply layouts:
// 3dbrew "FS:OpenArchive" (https://www.3dbrew.org/wiki/FS:OpenArchive), "FS:CloseArchive"
// (https://www.3dbrew.org/wiki/FS:CloseArchive), "FS:OpenFile"
// (https://www.3dbrew.org/wiki/FS:OpenFile), "FS:DeleteFile"
// (https://www.3dbrew.org/wiki/FS:DeleteFile), "FS:ControlArchive"
// (https://www.3dbrew.org/wiki/FS:ControlArchive), "FSFile:Read"
// (https://www.3dbrew.org/wiki/FSFile:Read), "FSFile:Write"
// (https://www.3dbrew.org/wiki/FSFile:Write), "FSFile:SetSize"
// (https://www.3dbrew.org/wiki/FSFile:SetSize) and "FSFile:Close"
// (https://www.3dbrew.org/wiki/FSFile:Close). Header only.
#ifndef TESTS_GUEST_SAVE_TEST_H
#define TESTS_GUEST_SAVE_TEST_H

#include "fs_test.h"

// The size of the synthetic save file the read/write tests use, and the neutral marker they
// store at offset 0x40 (save_dir.sh plants the same pattern).
#define SAVE_FILE_SIZE 0x14DCu
#define SAVE_MARKER_OFFSET 0x40u
static inline const char* save_marker(void) { return "guest save 052"; }
static inline uint8_t save_pattern(uint32_t i) {
  return (uint8_t)((i ^ (i >> 8)) & 0xFFu);
}
static inline void save_fill_pattern(uint8_t* buf, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) buf[i] = save_pattern(i);
  const char* marker = save_marker();
  for (uint32_t i = 0; marker[i] != 0 && SAVE_MARKER_OFFSET + i < size; ++i)
    buf[SAVE_MARKER_OFFSET + i] = (uint8_t)marker[i];
}

// Encode an ASCII path with its leading '/' into UTF-16 including the NUL; return its byte size.
static inline uint32_t save_utf16(const char* path, uint16_t* out) {
  uint32_t n = 0;
  while (path[n] != 0) {
    out[n] = (uint16_t)(unsigned char)path[n];
    ++n;
  }
  out[n] = 0;
  return (n + 1) * 2;
}

static inline void save_init(uint32_t fs) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08610042u;  // InitializeWithSdkVersion
  cmd[1] = 0x0b0502c8u;  // Version
  cmd[2] = 0x20u;        // ProcessId Header
  cmd[3] = 0;
  fs_send(fs);
  CHECK(cmd[0] == 0x08610040u);
  CHECK(cmd[1] == 0);
}

static inline uint32_t save_start(void) {
  const uint32_t fs = fs_session();
  save_init(fs);
  return fs;
}

static inline uint64_t save_open_archive(uint32_t fs) {
  static const uint16_t empty[1] = {0};
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080C00C2u;  // OpenArchive
  cmd[1] = 4;            // Archive ID: SaveData
  cmd[2] = 1;            // Path Type: EMPTY
  cmd[3] = 1;            // Path Size, with its NUL
  cmd[4] = (1u << 14) | 2;
  cmd[5] = (uint32_t)empty;
  fs_send(fs);
  CHECK(cmd[0] == 0x080C00C0u);
  CHECK(cmd[1] == 0);
  const uint64_t handle = (uint64_t)cmd[2] | ((uint64_t)cmd[3] << 32);
  CHECK(handle != 0);
  return handle;
}

static inline void save_close_archive_request(uint32_t fs, uint64_t handle) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080E0080u;  // CloseArchive
  cmd[1] = (uint32_t)handle;
  cmd[2] = (uint32_t)(handle >> 32);
  fs_send(fs);
}

static inline void save_close_archive(uint32_t fs, uint64_t handle) {
  save_close_archive_request(fs, handle);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x080E0040u);
  CHECK(cmd[1] == 0);
}

static inline void save_control_archive(uint32_t fs, uint64_t handle) {
  static uint8_t input, output;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080D0144u;  // ControlArchive
  cmd[1] = (uint32_t)handle;
  cmd[2] = (uint32_t)(handle >> 32);
  cmd[3] = 0;  // Action 0: commit save data changes
  cmd[4] = 1;
  cmd[5] = 1;
  cmd[6] = 0x1Au;
  cmd[7] = (uint32_t)&input;
  cmd[8] = 0x1Cu;
  cmd[9] = (uint32_t)&output;
  fs_send(fs);
  CHECK(cmd[0] == 0x080D0040u);
  CHECK(cmd[1] == 0);
}

static inline void save_open_request(uint32_t fs, uint64_t archive, uint32_t type, uint32_t size,
                                     uint32_t desc, uint32_t ptr, uint32_t flags, uint32_t attrs) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080201C2u;  // OpenFile
  cmd[1] = 0;
  cmd[2] = (uint32_t)archive;
  cmd[3] = (uint32_t)(archive >> 32);
  cmd[4] = type;
  cmd[5] = size;
  cmd[6] = flags;
  cmd[7] = attrs;
  cmd[8] = desc;
  cmd[9] = ptr;
  fs_send(fs);
}

static inline uint32_t save_open_file(uint32_t fs, uint64_t archive, const char* path,
                                      uint32_t flags) {
  static uint16_t utf16[256];
  const uint32_t bytes = save_utf16(path, utf16);
  save_open_request(fs, archive, 4, bytes, (bytes << 14) | 2, (uint32_t)utf16, flags, 0);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u);
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0x10u);
  CHECK(cmd[3] != 0);
  return cmd[3];
}

static inline uint32_t save_read(uint32_t file, uint64_t offset, uint32_t size, void* buf) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080200C2u;  // Read
  cmd[1] = (uint32_t)offset;
  cmd[2] = (uint32_t)(offset >> 32);
  cmd[3] = size;
  cmd[4] = (size << 4) | 0xCu;
  cmd[5] = (uint32_t)buf;
  fs_send(file);
  CHECK(cmd[0] == 0x08020080u);
  CHECK(cmd[1] == 0);
  return cmd[2];
}

static inline void save_set_size(uint32_t file, uint64_t size) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08050080u;  // SetSize
  cmd[1] = (uint32_t)size;
  cmd[2] = (uint32_t)(size >> 32);
  fs_send(file);
  CHECK(cmd[0] == 0x08050040u);
  CHECK(cmd[1] == 0);
}

static inline uint32_t save_write(uint32_t file, uint64_t offset, uint32_t size, const void* buf) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030102u;  // Write
  cmd[1] = (uint32_t)offset;
  cmd[2] = (uint32_t)(offset >> 32);
  cmd[3] = size;
  cmd[4] = 0x101;
  cmd[5] = (size << 4) | 0xAu;
  cmd[6] = (uint32_t)buf;
  fs_send(file);
  CHECK(cmd[0] == 0x08030080u);
  CHECK(cmd[1] == 0);
  return cmd[2];
}

static inline void save_close_file(uint32_t file) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08080000u;  // Close
  fs_send(file);
  CHECK(cmd[0] == 0x08080040u);
  CHECK(cmd[1] == 0);
}

#endif  // TESTS_GUEST_SAVE_TEST_H
