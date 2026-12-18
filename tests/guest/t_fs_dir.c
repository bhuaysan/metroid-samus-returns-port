#include "save_test.h"

// fs:USER OpenDirectory of the SaveData archive root and FSDir Read/Close of its entries.
// The DirectoryEntry layout is 3dbrew "Filesystem services", DirectoryEntry: UTF-16 name at
// +0, Always 1 at +0x21A, Attributes at +0x21C and u64 Entry Size at +0x220; entries are looked
// up by name because no saved page gives an order.
static uint8_t entries[2 * 0x228];

static uint32_t entry_name_is(const uint8_t* e, const char* name) {
  for (uint32_t i = 0; i < 0x20C / 2; ++i) {
    const uint16_t unit = (uint16_t)e[2 * i] | ((uint16_t)e[2 * i + 1] << 8);
    const uint8_t want = (uint8_t)name[i];
    if (unit != want) return 0;
    if (want == 0) return 1;
  }
  return 0;
}

static void check_entry(const uint8_t* e, uint32_t size) {
  CHECK(e[0x21A] == 1);                       // Always 1
  CHECK(e[0x21B] == 0);                       // Reserved
  for (uint32_t i = 0x20C; i < 0x21A; ++i) CHECK(e[i] == 0);   // 8.3 name and extension
  for (uint32_t i = 0x21C; i < 0x220; ++i) CHECK(e[i] == 0);   // Attributes
  uint64_t got = 0;
  for (uint32_t i = 0; i < 8; ++i) got |= (uint64_t)e[0x220 + i] << (8 * i);
  CHECK(got == size);
}

static void make_file(uint32_t fs, uint32_t archive, const uint8_t* path, uint32_t bytes,
                      uint32_t size) {
  sv_open_file(fs, archive, 6, 4, path, bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t file = cmd[3];
  cmd[0] = 0x08050080u; cmd[1] = size; cmd[2] = 0;   // SetSize
  sv_send(file);
  CHECK(cmd[0] == 0x08050040u && cmd[1] == 0);
  cmd[0] = 0x08080000u;                              // Close
  sv_send(file);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                // CloseHandle
  CHECK(h.r[0] == 0);
}

static void close_dir(uint32_t dir) {
  uint32_t* cmd = t_cmd();
  sv_dir_close(dir);
  CHECK(cmd[0] == 0x08020040u && cmd[1] == 0);
  struct Regs h = {{dir, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                // CloseHandle
  CHECK(h.r[0] == 0);
}

void test_main(void) {
  static uint8_t root[4];
  const uint32_t root_bytes = sv_utf16(root, 0, "/");
  CHECK(root_bytes == 4);
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  uint32_t* cmd = t_cmd();

  // An empty SaveData root: OpenDirectory replies with result 0, descriptor 0x10 and a handle.
  sv_open_dir(fs, archive, 4, root, root_bytes);
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0 && cmd[2] == 0x10u);
  const uint32_t dir = cmd[3];
  CHECK(dir != 0 && dir != fs && dir != archive);
  for (uint32_t i = 0; i < sizeof entries; ++i) entries[i] = 0xA5;
  sv_dir_read(dir, 1, entries);
  CHECK(cmd[0] == 0x08010080u && cmd[1] == 0 && cmd[2] == 0);
  CHECK(entries[0] == 0xA5);
  close_dir(dir);

  static uint8_t one_path[32], two_path[32];
  const uint32_t one_bytes = sv_utf16(one_path, 0, "/one.bin");
  const uint32_t two_bytes = sv_utf16(two_path, 0, "/second.dat");
  make_file(fs, archive, one_path, one_bytes, 0x12);
  make_file(fs, archive, two_path, two_bytes, 0x345);

  sv_open_dir(fs, archive, 4, root, root_bytes);
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0 && cmd[2] == 0x10u);
  const uint32_t again = cmd[3];
  CHECK(again != 0 && again != dir);
  uint32_t seen_one = 0, seen_two = 0;
  for (uint32_t call = 0; call < 3; ++call) {
    for (uint32_t i = 0; i < sizeof entries; ++i) entries[i] = 0xA5;
    sv_dir_read(again, 1, entries);
    CHECK(cmd[0] == 0x08010080u && cmd[1] == 0);
    if (call < 2) {
      CHECK(cmd[2] == 1);
      for (uint32_t i = 0x228; i < sizeof entries; ++i) CHECK(entries[i] == 0xA5);
      if (entry_name_is(entries, "one.bin")) {
        CHECK(!seen_one);
        seen_one = 1;
        check_entry(entries, 0x12);
      } else {
        CHECK(entry_name_is(entries, "second.dat") && !seen_two);
        seen_two = 1;
        check_entry(entries, 0x345);
      }
    } else {
      CHECK(cmd[2] == 0);
      for (uint32_t i = 0; i < sizeof entries; ++i) CHECK(entries[i] == 0xA5);
    }
  }
  CHECK(seen_one && seen_two);
  close_dir(again);

  static volatile uint8_t in = 0, out = 0;
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                       // ControlArchive: commit
  CHECK(cmd[0] == 0x080D0040u && cmd[1] == 0);
  sv_close_archive(fs, archive);
  CHECK(cmd[1] == 0);
  PASS("fs_dir");
}
