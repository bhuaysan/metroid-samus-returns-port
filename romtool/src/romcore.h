// romtool's core for the app's import of a decrypted card image: the same
// checks as `romtool verif`, the RomFS's range and code.elf, without printing.
// Implemented in romtool.cpp; the app compiles that file with
// -DROMTOOL_NO_MAIN. No exceptions are thrown (the app builds with -fno-exceptions).
#pragma once

#include <cstdint>
#include <string>

namespace romcore {

// Why a ROM is refused: unreadable (the file cannot be opened), cut_short (ends
// inside a header), not_card (no NCSD header), no_game (no game partition, NCCH
// or .code), encrypted (the extended header misses its hash), verif (a container
// hash or structure check failed), stopped (the progress callback asked to stop)
// and write (import_romfs could not write its copy: the ROM is fine).
enum class Kind { ok, unreadable, cut_short, not_card, no_game, encrypted,
                  verif, stopped, write };

const char* kind_name(Kind k);

struct Check {
  Kind kind = Kind::ok;
  std::string product_code;   // for ok: product code from NCCH+0x150
  std::string build;          // for ok: the ExeFS header's SHA-256 of .code, 64 lowercase
                              //   hex digits, read from the container
  std::string detail;         // for a refusal: what failed, in romtool's words
  uint64_t romfs_offset = 0;  // for ok: the RomFS's level 3 in the file, as `romfs-range`
  uint64_t romfs_size = 0;    //   prints it (the guest's --romfs <file>:<offset>:<size>)
};

// check()'s header checks alone (card, game partition, encryption, ExeFS .code
// entry), none of verif's: reads the headers (a few KiB) and hashes the 0x400-byte
// exheader, so it answers in milliseconds for any size of ROM. ok names what the
// container says (`product_code`, `build`) but does not prove the ROM intact;
// romfs_offset and romfs_size stay 0.
Check identify(const char* path);

// Bytes hashed so far of `total` while the RomFS's hash tree is checked; return false to stop.
using ProgressFn = bool (*)(void* ctx, uint64_t done, uint64_t total);

// Refuses anything but a decrypted, intact card image, in this order (card, game
// partition, encryption, ExeFS .code entry), then verif's hashes (exheader, ExeFS
// files, superblocks, the RomFS's whole hash tree). Every check compares against a
// hash the container itself carries.
Check check(const char* path, ProgressFn progress = nullptr, void* ctx = nullptr);

// The import in one pass over the ROM: check()'s checks in its order, and while the RomFS's
// level 3 is hashed against level 2, each run of matched blocks is written to
// <out_dir>/romfs.bin.part; then code.elf.part (write_code_elf's bytes); both are synced and
// renamed to romfs.bin and code.elf, and the directory synced. On ok the guest reads
// --romfs <out_dir>/romfs.bin:0:<romfs_size> (romfs_offset is 0). On any other kind out_dir
// holds none of romfs.bin, code.elf or their .part files - also none of an earlier import's.
// out_dir must exist. Progress counts the bytes hashed, as check()'s does.
Check import_romfs(const char* rom, const char* out_dir, ProgressFn progress = nullptr,
                   void* ctx = nullptr);

// <out_dir>/code.elf from the ROM's .code, as `romtool elf` writes it. False with *err set if
// the ROM has no readable .code or the file cannot be written.
bool write_code_elf(const char* path, const char* out_dir, std::string* err);

// One ExeFS file of the ROM by name, e.g. "icon": its bytes in *out. False with
// *err set when the ROM does not load, has no file of that name, the file is
// larger than max_size (a header field no hash covers must not size an allocation)
// or cannot be read.
bool read_exefs_file(const char* path, const char* name, uint32_t max_size, std::string* out,
                     std::string* err);

}  // namespace romcore
