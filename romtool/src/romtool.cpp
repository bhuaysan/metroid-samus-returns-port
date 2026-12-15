// romtool — NCSD/NCCH/ExeFS/RomFS reader.
//
// Clean-room implementation of the documented 3DS container layout.
// No third-party recompilation/decompilation source was consulted.
//
//   romtool verif   <rom.cci>            structural + hash verification, exit 1 on failure
//   romtool list    <rom.cci> [--json]   inventory (partitions, ExeFS, RomFS names)
//   romtool extract <rom.cci> --out DIR  ExeFS files + manifest.json (sha256, size)
//   romtool elf     <rom.cci> --out DIR  ELF32 wrapper around .code, for analysis
//   romtool payload <rom.cci> [--scan]   is .code actually ARM code? exit 1 if not
//   romtool tree    <rom.cci> [--limit N]  RomFS FST walk + its acceptance checks
//   romtool get     <rom.cci> <path> --out FILE   one RomFS file, e.g. a .shbin
//   romtool check   <rom.cci>            the app's import check (romcore.h), exit 1 on a refusal
//   romtool import  <rom.cci> --out DIR  the app's import (romcore.h): DIR/romfs.bin, DIR/code.elf
//   romtool selftest                     sha256 against FIPS 180-4's examples, and its engine
//
// Everything ROM-derived is written under --out and must stay inside build/.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "romcore.h"
#include "sha256.h"

namespace fs = std::filesystem;

// Without main (the app's import, romcore.h) the command functions below are not called; the
// linker drops them, and the warning about them would only say so.
#ifdef ROMTOOL_NO_MAIN
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

// ---------------------------------------------------------------- sha256 ----
// FIPS 180-4 in sha256.h (portable, and the ARMv8 instructions where present).
namespace {

std::string hex(const uint8_t* p, size_t n) {
  static const char* d = "0123456789abcdef";
  std::string s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; ++i) {
    s += d[p[i] >> 4];
    s += d[p[i] & 15];
  }
  return s;
}

std::string sha256_hex(const uint8_t* p, size_t n) {
  Sha256 h;
  h.update(p, n);
  auto d = h.digest();
  return hex(d.data(), d.size());
}

// --------------------------------------------------------------- helpers ---

uint32_t u32le(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
         (uint32_t(p[3]) << 24);
}
uint64_t u64le(const uint8_t* p) {
  return uint64_t(u32le(p)) | (uint64_t(u32le(p + 4)) << 32);
}

bool read_at(std::FILE* f, uint64_t off, void* buf, size_t n) {
  if (std::fseek(f, std::streamoff(off), SEEK_SET) != 0) return false;
  return std::fread(buf, 1, n, f) == n;
}

struct Report {
  int fails = 0;
  bool quiet = false;      // the import's check (romcore::check): nothing printed
  std::string first_fail;  // "<what>: <detail>" of the first failure
  void ok(const std::string& what, const std::string& detail = "") {
    if (!quiet) std::printf("  ok    %-34s %s\n", what.c_str(), detail.c_str());
  }
  void bad(const std::string& what, const std::string& detail) {
    if (!quiet) std::printf("  FAIL  %-34s %s\n", what.c_str(), detail.c_str());
    if (fails++ == 0) first_fail = what + ": " + detail;
  }
  void warn(const std::string& what, const std::string& detail) {
    if (!quiet) std::printf("  warn  %-34s %s\n", what.c_str(), detail.c_str());
  }
};

// Progress of the hashing over the RomFS: bytes hashed so far of `total`. A callback that
// returns false stops the hashing (the import's cancel).
struct Progress {
  bool (*fn)(void* ctx, uint64_t done, uint64_t total) = nullptr;
  void* ctx = nullptr;
  uint64_t done = 0, total = 0;
  bool stopped = false;
  bool step(uint64_t n) {
    done += n;
    if (fn != nullptr && !stopped && !fn(ctx, done, total)) stopped = true;
    return !stopped;
  }
};

// ------------------------------------------------------------ structures ---

struct NcsdHeader {
  uint32_t media_size = 0;      // in media units (0x200)
  uint64_t media_id = 0;
  struct Part { uint32_t units = 0, size = 0; } parts[8];
};

struct NcchHeader {
  uint64_t offset = 0;          // absolute file offset
  uint32_t content_size = 0;    // media units
  uint64_t partition_id = 0;
  uint16_t maker = 0, version = 0;
  uint64_t program_id = 0;
  std::string product_code;
  std::array<uint8_t, 32> exheader_hash{};
  uint32_t exheader_size = 0;
  uint32_t exefs_off = 0, exefs_size = 0, exefs_hash = 0;
  uint32_t romfs_off = 0, romfs_size = 0, romfs_hash = 0;
  // Superblock hashes cover the first 0x200 bytes of each region. They
  // authenticate the entry table, so a .code read through it is checked against
  // the container and not an offset of our making.
  std::array<uint8_t, 32> exefs_superblock_hash{}, romfs_superblock_hash{};
};

struct ExefsEntry {
  std::string name;
  uint32_t offset = 0, size = 0;
  // Per-file sha256 from the ExeFS header. Hashes are stored in reverse order:
  // the hash at offset 0x1E0 corresponds to the first ExeFS section, so entry i
  // owns 0x200 - 32*(i+1). This is what makes the extracted .code checkable
  // against the container instead of assumed.
  std::array<uint8_t, 32> hash{};
};

struct RomfsHeader {
  bool valid = false;
  std::vector<uint32_t> words;  // raw u32 view of the 0x5C-byte header
};

constexpr uint64_t kMediaUnit = 0x200;

bool parse_ncsd(std::FILE* f, NcsdHeader& out) {
  uint8_t h[0x200]{};
  if (!read_at(f, 0, h, sizeof h)) return false;
  if (std::memcmp(h + 0x100, "NCSD", 4) != 0) return false;
  out.media_size = u32le(h + 0x104);
  out.media_id = u64le(h + 0x108);
  for (int i = 0; i < 8; ++i) {
    out.parts[i].units = u32le(h + 0x120 + i * 8);
    out.parts[i].size = u32le(h + 0x124 + i * 8);
  }
  return true;
}

bool parse_ncch(std::FILE* f, uint64_t off, NcchHeader& out) {
  uint8_t h[0x200]{};
  if (!read_at(f, off, h, sizeof h)) return false;
  if (std::memcmp(h + 0x100, "NCCH", 4) != 0) return false;
  out.offset = off;
  out.content_size = u32le(h + 0x104);
  out.partition_id = u64le(h + 0x108);
  out.maker = uint16_t(u32le(h + 0x110) & 0xFFFF);
  out.version = uint16_t(u32le(h + 0x110) >> 16);
  out.program_id = u64le(h + 0x118);   // 0x114 is reserved
  out.product_code.assign(reinterpret_cast<const char*>(h + 0x150), 16);
  while (!out.product_code.empty() && out.product_code.back() == '\0')
    out.product_code.pop_back();
  std::memcpy(out.exheader_hash.data(), h + 0x160, 32);
  out.exheader_size = u32le(h + 0x180);
  out.exefs_off = u32le(h + 0x1A0);
  out.exefs_size = u32le(h + 0x1A4);
  out.exefs_hash = u32le(h + 0x1A8);
  out.romfs_off = u32le(h + 0x1B0);
  out.romfs_size = u32le(h + 0x1B4);
  out.romfs_hash = u32le(h + 0x1B8);
  std::memcpy(out.exefs_superblock_hash.data(), h + 0x1C0, 32);
  std::memcpy(out.romfs_superblock_hash.data(), h + 0x1E0, 32);
  return true;
}

std::vector<ExefsEntry> parse_exefs(std::FILE* f, const NcchHeader& n) {
  std::vector<ExefsEntry> v;
  const uint64_t base = n.offset + uint64_t(n.exefs_off) * kMediaUnit;
  uint8_t h[0x200]{};
  if (!read_at(f, base, h, sizeof h)) return v;
  // Entries are { char name[8], u32 offset, u32 size }.
  for (int i = 0; i < 10; ++i) {
    uint32_t off = u32le(h + i * 16 + 8), size = u32le(h + i * 16 + 0xC);
    if (size == 0) continue;
    std::string name(reinterpret_cast<const char*>(h + i * 16), 8);
    while (!name.empty() && name.back() == '\0') name.pop_back();
    for (char c : name) {
      if (c < 0x20 || c > 0x7e) return {};  // garbage header: refuse
    }
    ExefsEntry e{name, off, size};
    std::memcpy(e.hash.data(), h + 0x200 - 32 * (i + 1), 32);
    v.push_back(e);
  }
  return v;
}

bool parse_romfs(std::FILE* f, const NcchHeader& n, RomfsHeader& out) {
  const uint64_t base = n.offset + uint64_t(n.romfs_off) * kMediaUnit;
  uint8_t h[0x60]{};
  if (!read_at(f, base, h, sizeof h)) return false;
  if (std::memcmp(h, "IVFC", 4) != 0) return false;
  out.words.resize(0x60 / 4);
  for (int i = 0; i < 0x60 / 4; ++i) out.words[i] = u32le(h + i * 4);
  out.valid = true;
  return true;
}

// ---------------------------------------------------------------- RomFS -----
// The Level-3 partition is four sequential tables plus file data, and the tree
// is a set of offset-linked nodes (3dbrew "RomFS"). Field layout as verified on
// The layout: a file entry's +0x04 is the *next sibling file* — not the data
// offset, which is a u64 at +0x08. Chaining a directory's files through +0x04
// is the sibling link.

struct RomfsFile {
  std::string path;      // relative, no leading slash
  uint64_t offset = 0;   // within the file-data region
  uint64_t size = 0;
};

struct RomfsTree {
  bool valid = false;
  std::string error;
  uint32_t dir_meta_len = 0, file_meta_len = 0;
  size_t dir_entries = 0, file_entries = 0;
  size_t dirs_visited = 0;
  uint64_t data_region = 0;
  uint32_t file_data_off = 0;
  bool sequential = false, no_cycles = true, extents_inside = true;
  bool parents_agree = true;   // each file's +0x00 names the dir that reaches it
  std::vector<RomfsFile> files;
};

// Minimal UTF-8 encoding for UTF-16LE name fields; names are ASCII in practice
// but a lossy conversion would silently merge two different paths.
std::string utf16le_to_utf8(const uint8_t* p, uint32_t bytes) {
  std::string out;
  for (uint32_t i = 0; i + 1 < bytes; i += 2) {
    uint32_t c = uint32_t(p[i] | (p[i + 1] << 8));
    if (c >= 0xD800 && c <= 0xDFFF) { c = 0xFFFD; i += 2; }  // lone surrogate
    if (c < 0x80) {
      out.push_back(char(c));
    } else if (c < 0x800) {
      out.push_back(char(0xC0 | (c >> 6)));
      out.push_back(char(0x80 | (c & 0x3F)));
    } else {
      out.push_back(char(0xE0 | (c >> 12)));
      out.push_back(char(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(char(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

constexpr uint32_t kNoIndex = 0xFFFFFFFFu;

RomfsTree read_romfs_tree(std::FILE* f, const NcchHeader& n) {
  RomfsTree t;
  const uint64_t base = n.offset + uint64_t(n.romfs_off) * kMediaUnit;
  const uint64_t romfs_bytes = uint64_t(n.romfs_size) * kMediaUnit;

  uint8_t ivfc[0x60]{};
  if (!read_at(f, base, ivfc, sizeof ivfc) || std::memcmp(ivfc, "IVFC", 4) != 0) {
    t.error = "IVFC header missing";
    return t;
  }
  const uint64_t level3_size = u64le(ivfc + 0x44);   // logical size of level 3

  // The Level-3 header sits at 0x1000: the IVFC level-3 offset describes where
  // its *hash data* starts, so it cannot be used as the data start.
  if (romfs_bytes <= 0x1000) {
    t.error = "RomFS too small for a level-3 header";
    return t;
  }
  uint8_t hdr[0x28]{};
  if (!read_at(f, base + 0x1000, hdr, sizeof hdr)) {
    t.error = "level-3 header unreadable";
    return t;
  }
  const uint32_t hdr_len = u32le(hdr + 0x00);
  const uint32_t dir_hash_off = u32le(hdr + 0x04), dir_hash_len = u32le(hdr + 0x08);
  const uint32_t dir_meta_off = u32le(hdr + 0x0C), dir_meta_len = u32le(hdr + 0x10);
  const uint32_t file_hash_off = u32le(hdr + 0x14), file_hash_len = u32le(hdr + 0x18);
  const uint32_t file_meta_off = u32le(hdr + 0x1C), file_meta_len = u32le(hdr + 0x20);
  const uint32_t file_data_off = u32le(hdr + 0x24);

  // The tables are sequential and file data follows, 16-byte aligned. This is
  // the check that identifies the real header, so it is worth asserting.
  t.sequential = dir_hash_off == hdr_len &&
                 dir_meta_off == dir_hash_off + dir_hash_len &&
                 file_hash_off == dir_meta_off + dir_meta_len &&
                 file_meta_off == file_hash_off + file_hash_len &&
                 ((file_meta_off + file_meta_len + 15u) & ~15u) == file_data_off;
  t.dir_meta_len = dir_meta_len;
  t.file_meta_len = file_meta_len;
  t.data_region = level3_size > file_data_off ? level3_size - file_data_off : 0;
  t.file_data_off = file_data_off;

  constexpr uint32_t kMaxMeta = 64u << 20;  // refuse absurd tables, not truncate
  if (!t.sequential || dir_meta_len > kMaxMeta || file_meta_len > kMaxMeta) {
    t.error = "level-3 tables are not sequential or implausibly large";
    return t;
  }

  std::vector<uint8_t> dmeta(dir_meta_len), fmeta(file_meta_len);
  if (!read_at(f, base + 0x1000 + dir_meta_off, dmeta.data(), dmeta.size()) ||
      !read_at(f, base + 0x1000 + file_meta_off, fmeta.data(), fmeta.size())) {
    t.error = "metadata tables unreadable";
    return t;
  }

  struct DirNode { uint32_t sibling = kNoIndex, child = kNoIndex, first_file = kNoIndex; std::string name; };
  std::map<uint32_t, DirNode> dirs;
  for (uint32_t off = 0; off + 0x18 <= dmeta.size();) {
    const uint32_t nlen = u32le(&dmeta[off + 0x14]);
    if (nlen > 0x1000 || off + 0x18 + nlen > dmeta.size()) break;
    DirNode d;
    d.sibling = u32le(&dmeta[off + 0x04]);
    d.child = u32le(&dmeta[off + 0x08]);
    d.first_file = u32le(&dmeta[off + 0x0C]);
    d.name = utf16le_to_utf8(&dmeta[off + 0x18], nlen);
    dirs[off] = d;
    off += 0x18 + ((nlen + 3) & ~3u);
  }
  struct FileNode {
    uint32_t parent = kNoIndex, sibling = kNoIndex;
    uint64_t offset = 0, size = 0;
    std::string name;
  };
  std::map<uint32_t, FileNode> files;
  for (uint32_t off = 0; off + 0x20 <= fmeta.size();) {
    const uint32_t nlen = u32le(&fmeta[off + 0x1C]);
    if (nlen > 0x1000 || off + 0x20 + nlen > fmeta.size()) break;
    FileNode fe;
    fe.parent = u32le(&fmeta[off + 0x00]);
    fe.sibling = u32le(&fmeta[off + 0x04]);
    fe.offset = u64le(&fmeta[off + 0x08]);
    fe.size = u64le(&fmeta[off + 0x10]);
    fe.name = utf16le_to_utf8(&fmeta[off + 0x20], nlen);
    files[off] = fe;
    off += 0x20 + ((nlen + 3) & ~3u);
  }
  t.dir_entries = dirs.size();
  t.file_entries = files.size();
  if (dirs.find(0) == dirs.end()) {
    t.error = "no root directory at offset 0";
    return t;
  }

  // Walk from the root. Both chains are visited with a per-chain guard as well
  // as the global visited set: a cycle must be reported, never looped on.
  std::map<uint32_t, std::string> dir_path{{0, ""}};
  std::vector<uint32_t> pending{0};
  std::set<uint32_t> seen_dir{0};
  std::set<uint32_t> claimed_file;
  t.dirs_visited = 0;
  while (!pending.empty()) {
    const uint32_t d = pending.back();
    pending.pop_back();
    ++t.dirs_visited;
    const std::string& prefix = dir_path[d];
    for (uint32_t fo = dirs[d].first_file; fo != kNoIndex;) {
      auto it = files.find(fo);
      if (it == files.end()) { t.no_cycles = false; break; }
      if (!claimed_file.insert(fo).second) { t.no_cycles = false; break; }
      if (it->second.parent != d) t.parents_agree = false;
      t.files.push_back({prefix + "/" + it->second.name, it->second.offset, it->second.size});
      fo = it->second.sibling;
    }
    for (uint32_t c = dirs[d].child; c != kNoIndex;) {
      auto it = dirs.find(c);
      if (it == dirs.end()) { t.no_cycles = false; break; }
      if (!seen_dir.insert(c).second) { t.no_cycles = false; break; }
      dir_path[c] = prefix + "/" + it->second.name;
      pending.push_back(c);
      c = it->second.sibling;
    }
  }
  for (const auto& e : t.files)
    if (e.offset + e.size > t.data_region) t.extents_inside = false;
  t.valid = true;
  return t;
}

// ------------------------------------------------------------ IVFC chain ----
// The RomFS is wrapped in a three-level SHA-256 hash tree (3dbrew "RomFS",
// physical order as defined by the container):
//   master hash @0x60  ->  hashes the level-1 array
//   level-3 data @0x1000 (the FST + file data) -> hashed by the level-2 array
//   level-1 array @align(0x1000 + level3_size), level-2 array after it
// Every block is hashed zero-padded to the full block size, including the final
// short one — the tail block is the only place a naive implementation differs.

struct ChainResult {
  std::string error;
  size_t master_blocks = 0, l1_blocks = 0, l2_blocks = 0;
  size_t mismatches = 0;
  uint64_t first_bad_block = 0;
  std::string first_bad_layer;
};

// Where the import (romcore::import_romfs) writes level 3 while it is hashed: each run of
// blocks goes to `fd` only after every block in it matched, so the file never holds a byte the
// hash tree did not confirm. A failed write is kept in `error` (errno's words).
struct Level3Sink {
  int fd = -1;
  std::string error;
  bool write(const uint8_t* p, size_t n) {
    while (n > 0) {
      const ssize_t w = ::write(fd, p, n);
      if (w < 0 && errno == EINTR) continue;
      if (w <= 0) {
        error = w < 0 ? std::strerror(errno) : "nothing written";
        return false;
      }
      p += w;
      n -= size_t(w);
    }
    return true;
  }
};

// Hashes data_size bytes at data_off block by block against `hashes`, reading up to 1 MiB of
// blocks at a time. With a sink (the import), the first mismatch ends the layer (the ROM is
// refused, nothing more needs reading) and the matched bytes are written on; without one every
// mismatch is counted (verif's report).
bool verify_layer(std::FILE* f, uint64_t data_off, uint64_t data_size,
                  const std::vector<uint8_t>& hashes, uint32_t block,
                  const char* layer, ChainResult& r, Progress* progress,
                  Level3Sink* sink = nullptr) {
  const size_t n = size_t((data_size + block - 1) / block);
  const size_t per = std::max<size_t>(1, (size_t(1) << 20) / block);
  std::vector<uint8_t> buf(per * block);
  const auto mismatch = [&](size_t j) {
    if (!r.mismatches) {
      r.first_bad_block = j;
      r.first_bad_layer = layer;
    }
    ++r.mismatches;
  };
  for (size_t j0 = 0; j0 < n; j0 += per) {
    const size_t count = std::min(per, n - j0);
    const uint64_t at = uint64_t(j0) * block;
    const size_t take = size_t(std::min<uint64_t>(uint64_t(count) * block, data_size - at));
    if (!read_at(f, data_off + at, buf.data(), take)) return false;
    std::fill(buf.begin() + ptrdiff_t(take), buf.begin() + ptrdiff_t(count * block), 0);
    for (size_t k = 0; k < count; ++k) {
      const size_t j = j0 + k;
      if (j * 32 + 32 > hashes.size()) {
        mismatch(j);
        continue;
      }
      Sha256 s;
      s.update(&buf[k * block], block);
      auto d = s.digest();
      if (std::memcmp(d.data(), &hashes[j * 32], 32) != 0) mismatch(j);
    }
    if (sink != nullptr) {
      if (r.mismatches) return true;  // refused: the caller sees the mismatch
      if (!sink->write(buf.data(), take)) return true;  // the caller sees sink->error
    }
    if (progress != nullptr && !progress->step(take)) return true;  // stopped: the caller sees it
  }
  return true;
}

ChainResult verify_romfs_chain(std::FILE* f, const NcchHeader& n, Progress* progress = nullptr,
                               Level3Sink* sink = nullptr) {
  ChainResult r;
  const uint64_t base = n.offset + uint64_t(n.romfs_off) * kMediaUnit;
  const uint64_t region = uint64_t(n.romfs_size) * kMediaUnit;
  uint8_t ivfc[0x60]{};
  if (!read_at(f, base, ivfc, sizeof ivfc) || std::memcmp(ivfc, "IVFC", 4) != 0) {
    r.error = "IVFC header missing";
    return r;
  }
  const uint32_t master_size = u32le(ivfc + 0x08);
  const uint32_t b1 = u32le(ivfc + 0x1C), b2 = u32le(ivfc + 0x34), b3 = u32le(ivfc + 0x4C);
  const uint64_t l1_size = u64le(ivfc + 0x14), l2_size = u64le(ivfc + 0x2C),
                 l3_size = u64le(ivfc + 0x44);
  if (b1 != b2 || b2 != b3 || b1 < 9 || b1 > 20) {
    r.error = "per-level block sizes differ or are implausible";
    return r;
  }
  const uint32_t block = 1u << b1;
  const auto align_up = [&](uint64_t v) { return (v + block - 1) & ~uint64_t(block - 1); };
  const uint64_t p_l3 = 0x1000;
  const uint64_t p_l1 = align_up(p_l3 + l3_size);
  const uint64_t p_l2 = align_up(p_l1 + l1_size);
  if (master_size == 0 || master_size % 32 || 0x60 + uint64_t(master_size) > p_l3 ||
      l1_size == 0 || l2_size == 0 || l3_size == 0 || l3_size > region || l1_size > region ||
      l2_size > region || p_l2 + l2_size > region) {
    r.error = "hash arrays do not fit the RomFS region";
    return r;
  }

  auto read_array = [&](uint64_t off, uint64_t size, std::vector<uint8_t>& out) {
    out.resize(size_t(size));
    return read_at(f, base + off, out.data(), out.size());
  };
  std::vector<uint8_t> master, l1, l2;
  if (!read_array(0x60, master_size, master) || !read_array(p_l1, l1_size, l1) ||
      !read_array(p_l2, l2_size, l2)) {
    r.error = "hash arrays unreadable";
    return r;
  }
  r.master_blocks = master.size() / 32;
  r.l1_blocks = l1.size() / 32;
  r.l2_blocks = l2.size() / 32;

  // verify_layer takes absolute file offsets: p_* are region-relative.
  if (progress != nullptr) progress->total = l1_size + l2_size + l3_size;
  const auto go_on = [&] {
    return (progress == nullptr || !progress->stopped) && (sink == nullptr || r.mismatches == 0);
  };
  if (!verify_layer(f, base + p_l1, l1_size, master, block, "master -> level 1", r, progress) ||
      (go_on() && !verify_layer(f, base + p_l2, l2_size, l1, block, "level 1 -> level 2", r,
                                progress)) ||
      (go_on() && !verify_layer(f, base + p_l3, l3_size, l2, block, "level 2 -> level 3", r,
                                progress, sink))) {
    r.error = "short read while hashing";
  } else if (progress != nullptr && progress->stopped) {
    r.error = "stopped";
  } else if (sink != nullptr && !sink->error.empty()) {
    r.error = "cannot write the copy: " + sink->error;
  }
  return r;
}

// ------------------------------------------------------- payload sanity ----
// Is the ExeFS .code a program image? The gate exists so prose alone does not
// have to notice when that changes. Threshold: >= 60 % of words with cond==0xE
// (real ARM is 60-95 %, uniform random 6.25 %) and >= 1000 STMDB sp!,{...,lr}
// prologues per MiB.

struct CodeSetInfo {
  bool valid = false;
  uint32_t seg_addr[3]{};   // text, rodata, data
  uint32_t seg_size[3]{};
  uint32_t bss_size = 0;
  uint32_t stack_size = 0;  // main-thread stack, exheader +0x1C (3dbrew ExHeader, SCI)
};

// The three segment triples are {address, page count, size}, chained so that
// page_align(addr[i] + size[i]) == addr[i+1].
bool parse_codeset(std::FILE* f, const NcchHeader& n, CodeSetInfo& out) {
  std::vector<uint8_t> exh(n.exheader_size ? n.exheader_size : 0x400);
  if (exh.size() < 0x40 || !read_at(f, n.offset + 0x200, exh.data(), exh.size()))
    return false;
  static const int base[3] = {0x010, 0x020, 0x030};
  for (int i = 0; i < 3; ++i) {
    out.seg_addr[i] = u32le(&exh[base[i]]);
    out.seg_size[i] = u32le(&exh[base[i] + 8]);
  }
  out.bss_size = u32le(&exh[0x03C]);
  out.stack_size = u32le(&exh[0x01C]);
  out.valid = out.seg_size[0] != 0;
  return out.valid;
}

// A split read out of an exheader the NCCH header does not authenticate is a
// description of some other image: the triples are bytes like any others, so
// without the hash at NCCH+0x160 there is nothing to check them against. Callers
// that use the split to say which bytes are CODE must ask this first - a wrong
// split turns rodata into a function.
bool exheader_authentic(std::FILE* f, const NcchHeader& n) {
  std::vector<uint8_t> exh(n.exheader_size ? n.exheader_size : 0x400);
  if (exh.size() < 0x40 || !read_at(f, n.offset + 0x200, exh.data(), exh.size()))
    return false;
  Sha256 h;
  h.update(exh.data(), exh.size());
  const auto d = h.digest();
  return std::memcmp(d.data(), n.exheader_hash.data(), 32) == 0;
}

// ExHeader+0x0D bit 0 = "Compressed .code file" (3dbrew `ExHeader`, GBATEK `20Dh`).
// This one bit is the whole reason the payload looked like noise: when it is set
// the ExeFS .code is LZrev-compressed, so it is not code and must be decompressed
// before anything measures it. Returns false when the exheader cannot be read.
bool exheader_code_compressed(std::FILE* f, const NcchHeader& n, bool* compressed) {
  std::vector<uint8_t> exh(n.exheader_size ? n.exheader_size : 0x400);
  if (exh.size() < 0x10 || !read_at(f, n.offset + 0x200, exh.data(), exh.size()))
    return false;
  *compressed = (exh[0x0D] & 0x01) != 0;
  return true;
}

// LZrev ("reverse LZSS") as documented by GBATEK, `LZ Decompression Functions` ->
// `LZrev - Reverse Decompression`, which names "3DS .code files (within NCCH ExeFS
// filesystems)" as one of its users. Differences from ordinary LZSS that matter:
// src and dst are both consumed from the high end downwards, the length/offset
// header is replaced by a FOOTER, and a match copies from disp+3, not disp+1.
//
// Footer, relative to the end of the stored stream:
//   end-8 .. end-6   24-bit LE  compressed length, to locate `fin`
//   end-5            1 byte     footer length (8 when the footer is flush)
//   end-4 .. end-1   32-bit LE  delta: decoded size = stored size + delta
//
// The footer is part of .code, which only the ExeFS header's hash covers, and that header only
// the superblock hash in the unsigned NCCH header: a crafted image can pass every check with any
// delta. So the decoded size is bounded by the caller (`max_size`, the exheader's code span),
// never sized from the footer alone.
bool lzrev_decode(const std::vector<uint8_t>& src, uint64_t max_size, std::vector<uint8_t>* out,
                  std::string* err) {
  const size_t n = src.size();
  if (n < 16) { *err = "stored stream shorter than its footer"; return false; }
  const uint32_t delta = u32le(&src[n - 4]);
  const uint64_t dest_size = uint64_t(n) + delta;
  if (dest_size > max_size) {
    *err = "footer delta gives a decoded size of " + std::to_string(dest_size) +
           " B, more than the exheader's code span of " + std::to_string(max_size) + " B";
    return false;
  }
  const uint64_t footer_len = src[n - 5];
  out->assign(size_t(dest_size), 0);
  std::memcpy(out->data(), src.data(), n);
  int64_t dst = int64_t(dest_size) - 1;
  const int64_t fin = int64_t(n) - int64_t(u32le(&src[n - 8]) & 0x00FFFFFFu);
  int64_t s = int64_t(n) - int64_t(footer_len) - 1;
  uint32_t flagbits = 0;
  int numflags = 0;
  uint8_t* buf = out->data();
  while (s > fin) {
    if (numflags == 0) {
      if (s < 0) { *err = "flag byte read before the stream start"; return false; }
      flagbits = buf[s]; --s; numflags = 8;
    }
    --numflags;
    flagbits *= 2;
    if ((flagbits & 0x100) == 0) {
      if (dst < 0 || s < 0) { *err = "literal ran past the buffer"; return false; }
      buf[dst] = buf[s]; --dst; --s;
    } else {
      if (s < 1 || dst < 0) { *err = "match ran past the buffer"; return false; }
      const int64_t len = (buf[s] >> 4) + 3;
      const int64_t disp = int64_t((buf[s] & 0x0F)) * 256 + buf[s - 1] + 3;
      s -= 2;
      for (int64_t i = 0; i < len; ++i) {
        const int64_t from = dst + disp;
        if (dst < 0 || from >= int64_t(dest_size) || from < 0) {
          *err = "match referenced outside the decoded image";
          return false;
        }
        buf[dst] = buf[from];
        --dst;
      }
    }
  }
  return true;
}

struct PayloadMetrics {
  size_t bytes = 0;
  double al_fraction = 0.0;     // words whose top nibble is 0xE (AL condition)
  size_t prologues = 0;         // STMDB sp!, {..., lr}
  size_t epilogues = 0;         // BX lr
  size_t thumb_push = 0;        // B5xx push {..., lr}
  size_t thumb_pop = 0;         // BDxx pop {..., pc}
  size_t printable_runs = 0;    // runs of >= 8 printable ASCII bytes
  size_t defined_bytes = 0;     // 256-bin histogram width
  double entropy = 0.0;         // bits per byte, whole payload
};

PayloadMetrics analyse_payload(const std::vector<uint8_t>& b) {
  PayloadMetrics m;
  m.bytes = b.size();
  const size_t words = b.size() / 4;
  size_t al = 0;
  for (size_t i = 0; i < words; ++i) {
    const uint32_t w = u32le(&b[i * 4]);
    if ((w >> 28) == 0xE) ++al;
    if ((w & 0xFFFF4000u) == 0xE92D4000u) ++m.prologues;
    if (w == 0xE12FFF1Eu) ++m.epilogues;
  }
  m.al_fraction = words ? double(al) / double(words) : 0.0;
  const size_t halfwords = b.size() / 2;
  for (size_t i = 0; i < halfwords; ++i) {
    const uint16_t h = uint16_t(b[i * 2] | (b[i * 2 + 1] << 8));
    if ((h & 0xFF00) == 0xB500) ++m.thumb_push;
    if ((h & 0xFF00) == 0xBD00) ++m.thumb_pop;
  }
  size_t run = 0;
  for (uint8_t c : b) {
    const bool printable = c >= 0x20 && c <= 0x7e;
    if (printable) {
      ++run;
    } else {
      if (run >= 8) ++m.printable_runs;
      run = 0;
    }
  }
  if (run >= 8) ++m.printable_runs;

  std::array<size_t, 256> hist{};
  for (uint8_t c : b) ++hist[c];
  double h = 0.0;
  for (size_t c : hist) {
    if (!c) continue;
    ++m.defined_bytes;
    const double p = double(c) / double(b.size());
    h -= p * std::log2(p);
  }
  m.entropy = h;
  return m;
}

struct SweepResult {
  size_t windows = 0, al_strong = 0, code_like = 0;
  double max_al = 0.0;
  uint64_t max_off = 0, al_only_off = 0;
  // The longest *contiguous* run of code-like windows. A single 2 KiB window
  // proves nothing; a program image is thousands of them in a row, so this is
  // what locates a decoded image inside a memory dump.
  uint64_t run_off = 0;
  size_t run_windows = 0;
};

// Walk the whole media in 2 KiB windows, tiling it completely: if any real ARM
// code hides anywhere in the container (a mis-derived offset, another
// partition), this finds it. An empty result is a finding, so it is reported as
// a number, never as silence.
//
// Both criteria are required, because AL alone is not enough: 16-bit sample data
// puts 0xE_ in every fourth byte (0xE600 ~ -6656) and reaches 100 % AL with zero
// prologues on this dump. That is a measured false positive, not a hypothetical.
SweepResult sweep_media(std::FILE* f, uint64_t media_bytes) {
  constexpr uint64_t kWindow = 2048;
  constexpr size_t kMinProloguesPerWindow = 4;  // ~2000 per MiB
  SweepResult s;
  size_t run = 0;
  uint64_t run_off = 0;
  std::vector<uint8_t> buf(kWindow);
  // Tile the media completely, including a short final window: a blob smaller than
  // one window is still a blob, and reporting 0 windows for 2 KiB of solid code
  // would be a wrong answer rather than a conservative one.
  const uint64_t step = media_bytes < kWindow ? media_bytes : kWindow;
  for (uint64_t off = 0; off + 1 <= media_bytes; off += step) {
    const size_t want = size_t(std::min<uint64_t>(kWindow, media_bytes - off));
    if (!read_at(f, off, buf.data(), want)) break;
    const size_t words = want / 4;
    if (words == 0) break;
    size_t al = 0, prologues = 0;
    for (size_t i = 0; i < words; ++i) {
      const uint32_t w = u32le(&buf[i * 4]);
      if ((w >> 28) == 0xE) ++al;
      if ((w & 0xFFFF4000u) == 0xE92D4000u) ++prologues;
    }
    const double frac = double(al) / double(words);
    ++s.windows;
    if (frac > s.max_al) { s.max_al = frac; s.max_off = off; }
    if (frac >= 0.60) {
      ++s.al_strong;
      if (!s.al_only_off) s.al_only_off = off;
      if (prologues >= kMinProloguesPerWindow) {
        ++s.code_like;
        if (run == 0) run_off = off;
        ++run;
        if (run > s.run_windows) { s.run_windows = run; s.run_off = run_off; }
        continue;
      }
    }
    run = 0;
  }
  return s;
}

// --------------------------------------------------------------- commands ---
struct Loaded {
  NcsdHeader ncsd;
  NcchHeader ncch;
  std::vector<ExefsEntry> exefs;
  RomfsHeader romfs;
  uint64_t file_size = 0;
};

// Whether [off, off + n) lies inside the file. Every buffer sized from a header field is checked
// with this before it is allocated: the fields are not covered by the exheader hash, and a
// crafted or damaged ROM must be refused, not exhaust memory.
bool in_file(const Loaded& l, uint64_t off, uint64_t n) {
  return off <= l.file_size && n <= l.file_size - off;
}

bool load(const char* path, std::FILE*& f, Loaded& l, Report& r) {
  f = std::fopen(path, "rb");
  if (!f) {
    r.bad("open", std::strerror(errno));
    return false;
  }
  if (!parse_ncsd(f, l.ncsd)) {
    r.bad("NCSD header", "magic mismatch or unreadable");
    return false;
  }
  int first = -1;
  for (int i = 0; i < 8; ++i)
    if (l.ncsd.parts[i].size) { first = i; break; }
  if (first < 0) {
    r.bad("partition table", "no populated partition");
    return false;
  }
  const uint64_t ncch_off = uint64_t(l.ncsd.parts[first].units) * kMediaUnit;
  if (!parse_ncch(f, ncch_off, l.ncch)) {
    r.bad("NCCH header", "magic mismatch at 0x" + [&] {
      char b[32];
      std::snprintf(b, sizeof b, "%08llx", (unsigned long long)ncch_off);
      return std::string(b);
    }());
    return false;
  }
  l.exefs = parse_exefs(f, l.ncch);
  l.romfs.valid = parse_romfs(f, l.ncch, l.romfs);
  if (std::fseek(f, 0, SEEK_END) != 0 || std::ftell(f) < 0) {
    r.bad("file size", "unreadable");
    return false;
  }
  l.file_size = uint64_t(std::ftell(f));
  const NcchHeader& n = l.ncch;
  if (!in_file(l, n.offset + 0x200, n.exheader_size ? n.exheader_size : 0x400) ||
      !in_file(l, n.offset + uint64_t(n.exefs_off) * kMediaUnit,
               uint64_t(n.exefs_size) * kMediaUnit) ||
      !in_file(l, n.offset + uint64_t(n.romfs_off) * kMediaUnit,
               uint64_t(n.romfs_size) * kMediaUnit)) {
    r.bad("NCCH regions", "the exheader, ExeFS or RomFS reaches past the end of the file");
    return false;
  }
  return true;
}

int cmd_tree(const char* path, size_t limit) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  std::printf("romtool tree %s\n", path);
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }
  const RomfsTree t = read_romfs_tree(f, l.ncch);
  std::fclose(f);

  if (!t.valid) {
    r.bad("RomFS level-3 tree", t.error);
    std::printf("RESULT: FAIL\n");
    return 1;
  }
  // Acceptance checks for the FST, each its own line so a regression names itself
  // instead of showing up as a smaller file count.
  if (t.sequential)
    r.ok("level-3 tables sequential", "4 tables + 16-byte-aligned file data");
  else
    r.bad("level-3 tables sequential", "table offsets do not chain");
  if (t.dirs_visited == t.dir_entries && t.dirs_visited > 0)
    r.ok("directory metadata", std::to_string(t.dir_entries) + " entries, all reachable");
  else
    r.bad("directory metadata", std::to_string(t.dirs_visited) + "/" +
                                    std::to_string(t.dir_entries) + " reachable");
  if (t.files.size() == t.file_entries && t.file_entries > 0)
    r.ok("file metadata", std::to_string(t.file_entries) + " entries, all reachable");
  else
    r.bad("file metadata", std::to_string(t.files.size()) + "/" +
                               std::to_string(t.file_entries) + " reachable");
  if (t.no_cycles)
    r.ok("tree walk", "no cycles, no dangling links");
  else
    r.bad("tree walk", "cycle or dangling link");
  if (t.parents_agree)
    r.ok("file parent fields", "every file's +0x00 names its containing directory");
  else
    r.bad("file parent fields", "a file's +0x00 disagrees with the reaching directory");
  uint64_t bytes = 0;
  for (const auto& e : t.files) bytes += e.size;
  if (t.extents_inside)
    r.ok("data extents", std::to_string(bytes) + " of " +
                             std::to_string(t.data_region) + " B, all inside");
  else
    r.bad("data extents", "at least one file lies outside the data region");

  for (size_t i = 0; i < std::min(limit, t.files.size()); ++i)
    std::printf("  %s  (%llu B)\n", t.files[i].path.c_str(),
                (unsigned long long)t.files[i].size);
  if (limit < t.files.size())
    std::printf("  ... %zu more\n", t.files.size() - limit);
  std::printf("RESULT: %s\n", r.fails == 0 ? "PASS" : "FAIL");
  return r.fails == 0 ? 0 : 1;
}

int cmd_get(const char* path, const std::string& want, const fs::path& out) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }
  const RomfsTree t = read_romfs_tree(f, l.ncch);
  const RomfsFile* hit = nullptr;
  for (const auto& e : t.files)
    if (e.path == want || e.path == "/" + want) hit = &e;
  if (!t.valid || !hit) {
    std::printf("FAIL: %s not in the RomFS tree\n", want.c_str());
    std::fclose(f);
    return 1;
  }
  std::vector<uint8_t> buf(hit->size);
  const uint64_t base = l.ncch.offset + uint64_t(l.ncch.romfs_off) * kMediaUnit;
  if (!read_at(f, base + 0x1000 + t.file_data_off + hit->offset, buf.data(),
               buf.size())) {
    std::printf("FAIL: short read of %s\n", want.c_str());
    std::fclose(f);
    return 1;
  }
  std::fclose(f);
  std::FILE* o = std::fopen(out.string().c_str(), "wb");
  if (!o || std::fwrite(buf.data(), 1, buf.size(), o) != buf.size()) {
    if (o) std::fclose(o);
    std::printf("FAIL: cannot write %s\n", out.string().c_str());
    return 1;
  }
  std::fclose(o);
  std::printf("%s -> %s\n", hit->path.c_str(), out.string().c_str());
  std::printf("  %zu B  sha256 %s\n", buf.size(),
              sha256_hex(buf.data(), buf.size()).c_str());
  std::printf("RESULT: PASS\n");
  return 0;
}

// Where the RomFS level-3 image lies in the container, for the guest's --romfs option:
// archive 0x3 (SelfNCCH) with an all-zero 0xC-byte file path opens exactly that image
// It starts at romfs+0x1000 and is IVFC +0x44 bytes long. Printed only after the
// RomFS superblock hash and the whole IVFC hash chain verify; the chain's last
// level hashes those very bytes.
// Success prints one line, "<file>:0x<offset>:0x<size>", and nothing else.
int cmd_romfs_range(const char* path) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }
  const uint64_t base = l.ncch.offset + uint64_t(l.ncch.romfs_off) * kMediaUnit;
  uint8_t ivfc[0x200]{};
  if (!l.romfs.valid || !read_at(f, base, ivfc, sizeof ivfc)) {
    r.bad("RomFS header", "IVFC magic missing");
  } else {
    Sha256 s;
    s.update(ivfc, sizeof ivfc);
    if (std::memcmp(s.digest().data(), l.ncch.romfs_superblock_hash.data(), 32) != 0)
      r.bad("RomFS superblock sha256", "does not match");
    const ChainResult chain = verify_romfs_chain(f, l.ncch);
    if (!chain.error.empty())
      r.bad("RomFS merkle chain", chain.error);
    else if (chain.mismatches != 0)
      r.bad("RomFS merkle chain", std::to_string(chain.mismatches) + " block(s) mismatch");
  }
  std::fclose(f);
  if (r.fails != 0) { std::printf("RESULT: FAIL\n"); return 1; }
  std::printf("%s:0x%llx:0x%llx\n", path, (unsigned long long)(base + 0x1000),
              (unsigned long long)u64le(ivfc + 0x44));
  return 0;
}

// Level 3 of the RomFS (its FST and file data): at +0x1000 of the region, its size at IVFC
// +0x44 (verify_romfs_chain's layout). False when the IVFC header cannot be read.
bool romfs_level3(std::FILE* f, const Loaded& l, uint64_t* offset, uint64_t* size) {
  const uint64_t base = l.ncch.offset + uint64_t(l.ncch.romfs_off) * kMediaUnit;
  uint8_t ivfc[0x60]{};
  if (!l.romfs.valid || !read_at(f, base, ivfc, sizeof ivfc)) return false;
  *offset = base + 0x1000;
  *size = u64le(ivfc + 0x44);
  return true;
}

// verif's checks, reported through r only: the CLI's verif prints them, the import's check
// (romcore::check) keeps the first failure. One definition of "the image is intact" for both.
void verify_loaded(std::FILE* f, const Loaded& l, Report& r, Progress* progress,
                   Level3Sink* sink = nullptr) {
  // 1. exheader hash: proves the NCCH is decrypted and intact.
  std::vector<uint8_t> exh(l.ncch.exheader_size ? l.ncch.exheader_size : 0x400);
  if (!read_at(f, l.ncch.offset + 0x200, exh.data(), exh.size())) {
    r.bad("exheader readable", "short read");
  } else {
    auto got = Sha256();
    got.update(exh.data(), exh.size());
    auto d = got.digest();
    if (std::memcmp(d.data(), l.ncch.exheader_hash.data(), 32) == 0)
      r.ok("exheader sha256", "decrypted + intact");
    else
      r.bad("exheader sha256",
            "expected " + hex(l.ncch.exheader_hash.data(), 32) + " got " +
                hex(d.data(), 32));
  }

  // 2. ExeFS sanity.
  const uint64_t exefs_base = l.ncch.offset + uint64_t(l.ncch.exefs_off) * kMediaUnit;
  const uint64_t exefs_data = exefs_base + 0x200;
  if (l.exefs.empty()) {
    r.bad("ExeFS entries", "unreadable or implausible");
  } else {
    uint64_t total = 0;
    bool sane = true;
    for (const auto& e : l.exefs) {
      total += e.size;
      if (e.offset + e.size > uint64_t(l.ncch.exefs_size) * kMediaUnit + 0x200)
        sane = false;
    }
    if (sane)
      r.ok("ExeFS entries",
           std::to_string(l.exefs.size()) + " files, " +
               std::to_string(total / 1024) + " KiB");
    else
      r.bad("ExeFS entries", "entry outside ExeFS region");

    // The header's own per-file hashes: these say the bytes we read are the
    // bytes the container describes, so a surprising payload cannot be blamed on
    // our extraction.
    size_t matched = 0;
    std::string first_bad;
    for (const auto& e : l.exefs) {
      if (!in_file(l, exefs_data + e.offset, e.size)) continue;  // counted as a mismatch
      std::vector<uint8_t> buf(e.size);
      if (!read_at(f, exefs_data + e.offset, buf.data(), buf.size())) continue;
      Sha256 s;
      s.update(buf.data(), buf.size());
      auto d = s.digest();
      if (std::memcmp(d.data(), e.hash.data(), 32) == 0)
        ++matched;
      else if (first_bad.empty())
        first_bad = e.name;
    }
    if (matched == l.exefs.size())
      r.ok("ExeFS per-file sha256",
           std::to_string(matched) + "/" + std::to_string(l.exefs.size()) +
               " match");
    else
      r.bad("ExeFS per-file sha256",
            std::to_string(matched) + "/" + std::to_string(l.exefs.size()) +
                " match, first mismatch: " + first_bad);
  }

  // 3. RomFS container.
  if (l.romfs.valid)
    r.ok("RomFS header", "IVFC, " +
                             std::to_string(uint64_t(l.ncch.romfs_size) * kMediaUnit /
                                            1048576) +
                             " MiB");
  else
    r.bad("RomFS header", "IVFC magic missing");

  // 4. Superblock hashes: they authenticate the region headers, i.e. the very
  //    entry table .code is read through. Without them "the payload is not
  //    code" could always be our offset rather than the container's.
  auto check_superblock = [&](const char* what, uint64_t off,
                              const std::array<uint8_t, 32>& want) {
    uint8_t h[0x200]{};
    if (!read_at(f, off, h, sizeof h)) {
      r.bad(what, "short read");
      return;
    }
    Sha256 s;
    s.update(h, sizeof h);
    auto d = s.digest();
    if (std::memcmp(d.data(), want.data(), 32) == 0)
      r.ok(what, "sha256 of first 0x200 bytes matches");
    else
      r.bad(what, "expected " + hex(want.data(), 32) + " got " + hex(d.data(), 32));
  };
  check_superblock("ExeFS superblock sha256",
                   l.ncch.offset + uint64_t(l.ncch.exefs_off) * kMediaUnit,
                   l.ncch.exefs_superblock_hash);
  check_superblock("RomFS superblock sha256",
                   l.ncch.offset + uint64_t(l.ncch.romfs_off) * kMediaUnit,
                   l.ncch.romfs_superblock_hash);

  // Last, after every small check: the import's sink then receives level 3 only from a ROM
  // whose headers, ExeFS and superblocks passed (r.fails == 0 is checked by the caller).
  if (sink != nullptr && r.fails != 0) return;  // refused already: no byte is copied
  const ChainResult chain = verify_romfs_chain(f, l.ncch, progress, sink);
  if (!chain.error.empty())
    r.bad("RomFS merkle chain", chain.error);
  else if (chain.mismatches == 0)
    r.ok("RomFS merkle chain", std::to_string(chain.l2_blocks) + " + " +
                                   std::to_string(chain.l1_blocks) + " + " +
                                   std::to_string(chain.master_blocks) +
                                   " hashes, all match");
  else
    r.bad("RomFS merkle chain", std::to_string(chain.mismatches) +
                                   " block(s) mismatch, first in \"" +
                                   chain.first_bad_layer + "\" at block " +
                                   std::to_string(chain.first_bad_block));
}

int cmd_verif(const char* path) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  std::printf("romtool verif %s\n", path);
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }

  std::printf("  ncsd media size 0x%06x units (%.1f MiB), media id %016llx\n",
              l.ncsd.media_size, double(l.ncsd.media_size) * 512.0 / 1048576.0,
              (unsigned long long)l.ncsd.media_id);
  verify_loaded(f, l, r, nullptr);

  std::printf("  --- info (not verified) ---\n");
  std::printf("  product code   %s\n", l.ncch.product_code.c_str());
  std::printf("  program id     %016llx\n", (unsigned long long)l.ncch.program_id);
  std::printf("  ExeFS @0x%08llx  RomFS @0x%08llx\n",
              (unsigned long long)(l.ncch.offset + uint64_t(l.ncch.exefs_off) * kMediaUnit),
              (unsigned long long)(l.ncch.offset + uint64_t(l.ncch.romfs_off) * kMediaUnit));

  std::fclose(f);
  std::printf("RESULT: %s\n", r.fails == 0 ? "PASS" : "FAIL");
  return r.fails == 0 ? 0 : 1;
}

int cmd_list(const char* path, bool json) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }
  const RomfsTree tree = read_romfs_tree(f, l.ncch);
  std::fclose(f);

  if (json) {
    std::printf("{\n  \"product_code\": \"%s\",\n", l.ncch.product_code.c_str());
    std::printf("  \"program_id\": \"%016llx\",\n", (unsigned long long)l.ncch.program_id);
    std::printf("  \"exefs\": [\n");
    for (size_t i = 0; i < l.exefs.size(); ++i)
      std::printf("    {\"name\": \"%s\", \"size\": %u}%s\n", l.exefs[i].name.c_str(),
                  l.exefs[i].size, i + 1 == l.exefs.size() ? "" : ",");
    std::printf("  ],\n  \"romfs\": {\"directories\": %zu, \"files\": %zu}\n}\n",
                tree.dirs_visited, tree.files.size());
    return 0;
  }

  std::printf("partitions:\n");
  for (int i = 0; i < 8; ++i)
    if (l.ncsd.parts[i].size)
      std::printf("  [%d] 0x%08x units  %.1f MiB\n", i, l.ncsd.parts[i].units,
                  double(l.ncsd.parts[i].size) * 512.0 / 1048576.0);
  std::printf("exefs (offset, size, name):\n");
  for (const auto& e : l.exefs)
    std::printf("  0x%08x  %8u  %s%s\n", e.offset, e.size, e.name.c_str(),
                e.name == ".code" ? "   <- recompiler input" : "");
  std::printf("romfs: %zu directories, %zu files (FST walk)\n", tree.dirs_visited,
              tree.files.size());
  return 0;
}

// Wrap the decoded 3DS .code in an ELF32 ARM ET_EXEC so stock tooling (Ghidra, REA,
// readelf, objdump) will open it.
//
// The segments come from the exheader's Code Set Info, not from a guess: .text is
// executable, .rodata is read-only and NOT executable, .data is writable, and .bss
// is the writable tail with no file content. That split matters for analysis - a
// loader that maps rodata as executable gets it disassembled as code, which inflates
// procedure counts with artifacts and hides real ones among them.
//
// When the split cannot be applied - the exheader is unreadable, its sha256 is not
// the one the NCCH header carries, or its triples do not fit the image - the ELF
// carries one flat RX segment and NO symbols: the segment is executable because the
// real range is unknown, not because every byte in it is code.
//
// Analysis-only artifact: never linked, never executed, and the entry point is the
// image base because the ExHeader's Code Set Info carries extents (three
// {address, pages, size} triples at +0x010/+0x020/+0x030), not an entry.
struct ElfSegment {
  uint32_t vaddr;
  uint32_t offset;   // into `code`
  uint32_t filesz;
  uint32_t memsz;    // includes page rounding and, for .data, .bss
  uint32_t flags;    // ELF p_flags: PF_X=1, PF_W=2, PF_R=4
  const char* name;
};

// A prologue is a decodable word, so "a function starts here" is a fact about the
// bytes, not an analyser's guess; where it ENDS is not decodable, hence no length.
struct PrologueSeed {
  uint32_t addr;
  bool thumb;
};

// ARM ARM (ARMv7-A/R, DDI 0406C) A5.6 and the STM/LDM entry in A7.7: a compiler's
// prologue `STMDB sp!, {..., lr}` is cond AL, bits 27-25 = 100, P=1 U=0 S=0 W=1
// L=0, Rn = sp, register-list bit 14 (LR) set and bit 15 (PC) clear, so
//     (w & 0xFFFFC000) == 0xE92D4000
// Thumb-1 PUSH is the 16-bit `1011 010M register_list` encoding: 0xB4xx, and
// 0xB5xx once M = 1 puts LR in the list. The two masks cannot both fire at one
// address: an ARM push's low half has bit 15 clear (bit 14 is LR), and 0xB5xx has
// bit 15 set, so an address is seeded once. Thumb seeds set bit 0 of st_value,
// which is how the Arm ELF ABI (IHI 0045, symbol values) says "decode these bytes
// as Thumb"; without it an analyser reads ARM and the seed is worse than nothing.
void scan_prologues(const std::vector<uint8_t>& code, const ElfSegment& seg,
                    std::vector<PrologueSeed>* out) {
  const size_t end = std::min<size_t>(size_t(seg.offset) + seg.filesz, code.size());
  for (size_t o = seg.offset; o + 4 <= end; o += 4)
    if ((u32le(&code[o]) & 0xFFFFC000u) == 0xE92D4000u)
      out->push_back({seg.vaddr + uint32_t(o - seg.offset), false});
  for (size_t o = seg.offset; o + 2 <= end; o += 2) {
    const uint16_t h = uint16_t(code[o] | (code[o + 1] << 8));
    if ((h & 0xFF00u) == 0xB500u)
      out->push_back({seg.vaddr + uint32_t(o - seg.offset), true});
  }
  std::sort(out->begin(), out->end(),
            [](const PrologueSeed& a, const PrologueSeed& b) {
              return a.addr != b.addr ? a.addr < b.addr : a.thumb < b.thumb;
            });
}

bool write_elf32_arm(const fs::path& dst, const std::vector<uint8_t>& code,
                     uint32_t base, const std::vector<ElfSegment>& segs,
                     bool seed_prologues, std::string& err, size_t* seed_count,
                     uint32_t stack_size) {
  struct __attribute__((packed)) Elf32Ehdr {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
  };
  struct __attribute__((packed)) Elf32Phdr {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
  };
  struct __attribute__((packed)) Elf32Shdr {
    uint32_t name, type, flags, addr, offset, size, link, info, addralign, entsize;
  };
  struct __attribute__((packed)) Elf32Sym {
    uint32_t name, value, size;
    uint8_t info, other;
    uint16_t shndx;
  };
  if (segs.empty()) { err = "no segments to emit"; return false; }

  Elf32Ehdr eh{};
  const uint8_t ident[16] = {0x7f, 'E', 'L', 'F', 1 /*ELFCLASS32*/,
                             1 /*ELFDATA2LSB*/, 1 /*EV_CURRENT*/, 0,
                             0, 0, 0, 0, 0, 0, 0, 0};
  std::memcpy(eh.ident, ident, 16);
  eh.type = 2;        // ET_EXEC
  eh.machine = 40;    // EM_ARM
  eh.version = 1;
  eh.entry = base;
  eh.phoff = sizeof(Elf32Ehdr);
  eh.flags = 0x05000000;  // EF_ARM_EABI_VER5
  eh.ehsize = sizeof(Elf32Ehdr);
  eh.phentsize = sizeof(Elf32Phdr);
  eh.phnum = uint16_t(segs.size() + (stack_size ? 1 : 0));

  // One copy of the bytes, addressed by each segment. p_offset must be congruent
  // with p_vaddr modulo the page size, which holds because both are page-derived.
  const uint32_t kDataOff = 0x1000;
  std::vector<Elf32Phdr> phdrs;
  for (const auto& sg : segs) {
    Elf32Phdr ph{};
    ph.type = 1;  // PT_LOAD
    ph.offset = kDataOff + sg.offset;
    ph.vaddr = ph.paddr = sg.vaddr;
    ph.filesz = sg.filesz;
    ph.memsz = sg.memsz;
    ph.flags = sg.flags;
    ph.align = 0x1000;
    phdrs.push_back(ph);
  }
  // The main thread's stack size travels in PT_GNU_STACK, the header ELF already has
  // for it, so a loader needs this one file and cannot forget a second argument. It
  // maps nothing: offset, vaddr and filesz stay zero.
  if (stack_size) {
    Elf32Phdr ph{};
    ph.type = 0x6474e551;  // PT_GNU_STACK
    ph.memsz = stack_size;
    ph.flags = 6;  // R|W, never executable
    ph.align = 0x10;
    phdrs.push_back(ph);
  }

  // Seeds come from the executable segment alone: rodata that happens to decode as
  // a push is the artifact this ELF's split exists to keep out of the symbol table.
  // That argument needs the split. A caller that fell back to one flat segment has
  // an executable range only because the real one is unknown, so it passes false and
  // gets an empty table: "these bytes run" is not something it can say.
  std::vector<PrologueSeed> seeds;
  size_t exec_index = segs.size();
  for (size_t i = 0; i < segs.size(); ++i)
    if (segs[i].flags & 1) { exec_index = i; break; }
  if (seed_prologues && exec_index < segs.size())
    scan_prologues(code, segs[exec_index], &seeds);
  if (seed_count) *seed_count = seeds.size();

  // Sections: one per PT_LOAD segment (so st_shndx can name the segment a symbol
  // lives in), then .symtab/.strtab/.shstrtab. A loader ignores all of this; the
  // analyser does not.
  const uint16_t kSegSec = 1;                       // section 0 is the null section
  const uint16_t kSymSec = uint16_t(1 + segs.size());
  const uint16_t kStrSec = uint16_t(kSymSec + 1);
  const uint16_t kShStrSec = uint16_t(kStrSec + 1);

  std::string strtab(1, '\0');
  std::vector<Elf32Sym> syms(1);  // index 0 is the required null symbol
  for (const auto& s : seeds) {
    char nm[32];
    std::snprintf(nm, sizeof nm, "sub_%08x", s.addr);
    Elf32Sym e{};
    e.name = uint32_t(strtab.size());
    e.value = s.addr | (s.thumb ? 1u : 0u);  // bit 0: decode these bytes as Thumb
    e.size = 0;                              // a prologue does not tell you the end
    e.info = 0x12;                           // STB_GLOBAL (1) << 4 | STT_FUNC (2)
    e.shndx = uint16_t(kSegSec + exec_index);
    strtab += nm;
    strtab += '\0';
    syms.push_back(e);
  }
  std::string shstr(1, '\0');
  std::vector<uint32_t> seg_name_at;
  auto add_name = [&shstr](const char* s) {
    const uint32_t at = uint32_t(shstr.size());
    shstr += s;
    shstr += '\0';
    return at;
  };
  for (const auto& sg : segs) seg_name_at.push_back(add_name(sg.name));
  const uint32_t n_symtab = add_name(".symtab");
  const uint32_t n_strtab = add_name(".strtab");
  const uint32_t n_shstrtab = add_name(".shstrtab");

  std::vector<uint8_t> tail;  // symtab, strtab, shstrtab, section headers
  uint32_t cur = kDataOff + uint32_t(code.size());
  auto align4 = [&] {
    while (cur % 4) { tail.push_back(0); ++cur; }
  };
  auto emit = [&](const void* p, size_t n) {
    const uint32_t at = cur;
    const uint8_t* b = static_cast<const uint8_t*>(p);
    tail.insert(tail.end(), b, b + n);
    cur += uint32_t(n);
    return at;
  };
  align4();
  const uint32_t sym_off = emit(syms.data(), syms.size() * sizeof(Elf32Sym));
  const uint32_t str_off = emit(strtab.data(), strtab.size());
  const uint32_t shstr_off = emit(shstr.data(), shstr.size());
  align4();

  std::vector<Elf32Shdr> shdrs(kShStrSec + 1);  // [0] is the null section
  for (size_t i = 0; i < segs.size(); ++i)
    shdrs[kSegSec + i] = Elf32Shdr{seg_name_at[i], 1 /*SHT_PROGBITS*/,
                                   2 /*SHF_ALLOC*/ |
                                       ((segs[i].flags & 2) ? 1u : 0u) /*SHF_WRITE*/ |
                                       ((segs[i].flags & 1) ? 4u : 0u) /*EXECINSTR*/,
                                   segs[i].vaddr, kDataOff + segs[i].offset,
                                   segs[i].filesz, 0, 0, 4, 0};
  shdrs[kSymSec] = Elf32Shdr{n_symtab, 2 /*SHT_SYMTAB*/, 0, 0, sym_off,
                             uint32_t(syms.size() * sizeof(Elf32Sym)), kStrSec,
                             1 /*first non-local: the null entry is local*/, 4,
                             sizeof(Elf32Sym)};
  shdrs[kStrSec] = Elf32Shdr{n_strtab, 3 /*SHT_STRTAB*/, 0, 0, str_off,
                             uint32_t(strtab.size()), 0, 0, 1, 0};
  shdrs[kShStrSec] = Elf32Shdr{n_shstrtab, 3 /*SHT_STRTAB*/, 0, 0, shstr_off,
                               uint32_t(shstr.size()), 0, 0, 1, 0};
  const uint32_t shoff = emit(shdrs.data(), shdrs.size() * sizeof(Elf32Shdr));

  eh.shoff = shoff;
  eh.shentsize = sizeof(Elf32Shdr);
  eh.shnum = uint16_t(shdrs.size());
  eh.shstrndx = kShStrSec;

  std::FILE* o = std::fopen(dst.string().c_str(), "wb");
  if (!o) { err = "cannot open output"; return false; }
  bool ok = std::fwrite(&eh, 1, sizeof eh, o) == sizeof eh;
  ok = ok && std::fwrite(phdrs.data(), sizeof(Elf32Phdr), phdrs.size(), o) ==
               phdrs.size();
  std::vector<uint8_t> pad(kDataOff - sizeof eh - phdrs.size() * sizeof(Elf32Phdr), 0);
  ok = ok && std::fwrite(pad.data(), 1, pad.size(), o) == pad.size();
  ok = ok && std::fwrite(code.data(), 1, code.size(), o) == code.size();
  ok = ok && std::fwrite(tail.data(), 1, tail.size(), o) == tail.size();
  ok = std::fclose(o) == 0 && ok;  // a full disk may show only at the last flush
  if (!ok) err = "short write";
  return ok;
}

// The largest image a compressed .code may decode to: the page-aligned span from the text
// segment's address to the end of the data segment (cmd_payload checks a decoded image against
// exactly this span), and never more than kMaxCodeImage. False when the triples do not parse or
// do not ascend.
// ASSUMPTION: a 3DS application's code image is at most 64 MiB (the Old 3DS gives an application
// 64 MiB, APPMEMTYPE 0); flips if a real .code decodes to more.
constexpr uint64_t kMaxCodeImage = uint64_t(64) << 20;
bool code_span(std::FILE* f, const NcchHeader& n, uint64_t* span) {
  CodeSetInfo cs;
  if (!parse_codeset(f, n, cs)) return false;
  const uint64_t end = (uint64_t(cs.seg_addr[2]) + cs.seg_size[2] + 0xFFFu) & ~uint64_t(0xFFF);
  if (end <= cs.seg_addr[0]) return false;
  *span = std::min(end - cs.seg_addr[0], kMaxCodeImage);
  return true;
}

// Read the ExeFS .code and, when ExHeader+0x0D bit 0 says so, decode it. Every
// consumer that wants machine code must go through this, or it will analyse
// compressed bytes and conclude there is no program in the image at all.
bool load_code_image(std::FILE* f, const Loaded& l, std::vector<uint8_t>* out,
                     std::vector<uint8_t>* stored, bool* was_compressed,
                     std::string* err) {
  const ExefsEntry* code_entry = nullptr;
  for (const auto& e : l.exefs)
    if (e.name == ".code") code_entry = &e;
  if (!code_entry) { *err = "no .code in ExeFS"; return false; }
  const uint64_t data = l.ncch.offset + uint64_t(l.ncch.exefs_off) * kMediaUnit + 0x200;
  if (!in_file(l, data + code_entry->offset, code_entry->size)) {
    *err = ".code reaches past the end of the file";
    return false;
  }
  stored->assign(code_entry->size, 0);
  if (!read_at(f, data + code_entry->offset, stored->data(), stored->size())) {
    *err = "short read of .code";
    return false;
  }
  bool compressed = false;
  *was_compressed = exheader_code_compressed(f, l.ncch, &compressed) && compressed;
  if (!*was_compressed) { *out = *stored; return true; }
  uint64_t span = 0;
  if (!code_span(f, l.ncch, &span)) {
    *err = "the exheader gives no code span to bound the decoded .code";
    return false;
  }
  return lzrev_decode(*stored, span, out, err);
}

int cmd_payload(const char* path, bool scan) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  std::printf("romtool payload %s\n", path);
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }

  std::vector<uint8_t> stored_buf, buf;
  bool was_compressed = false;
  std::string read_err;
  if (!load_code_image(f, l, &buf, &stored_buf, &was_compressed, &read_err)) {
    std::printf("FAIL: %s\nRESULT: FAIL\n", read_err.c_str());
    std::fclose(f);
    return 1;
  }

  CodeSetInfo cs;
  const bool have_cs = parse_codeset(f, l.ncch, cs);

  std::printf("  .code stored   %zu B (%.2f MiB)  sha256 %s\n", stored_buf.size(),
              double(stored_buf.size()) / 1048576.0,
              sha256_hex(stored_buf.data(), stored_buf.size()).c_str());

  // The exheader settles this before any statistic does: bit 0 of ExHeader+0x0D
  // says the stored bytes are LZrev-compressed, so measuring them as machine code
  // is a category error - the error this project made for a day.
  if (was_compressed) {
    std::printf("  exheader flag  .code compressed (ExHeader+0x0D bit 0 set) -> "
                "LZrev decoded\n");
    std::printf("  .code decoded  %zu B (%.2f MiB)  sha256 %s\n", buf.size(),
                double(buf.size()) / 1048576.0,
                sha256_hex(buf.data(), buf.size()).c_str());
  } else {
    std::printf("  exheader flag  .code NOT compressed (ExHeader+0x0D bit 0 clear)\n");
  }

  const PayloadMetrics m = analyse_payload(buf);

  // Structural feasibility: an uncompressed .code is the flat sum of the
  // exheader's segments. If the ExeFS is too small to hold that, the payload is
  // either compressed or not the program image at all — a second, independent
  // reason to distrust it, and one no entropy statistic can supply.
  uint64_t required = 0;
  if (have_cs) {
    for (int i = 0; i < 3; ++i) required += cs.seg_size[i];
    std::printf("  exheader image text %u + rodata %u + data %u = %llu B (%.2f MiB)\n",
                cs.seg_size[0], cs.seg_size[1], cs.seg_size[2],
                (unsigned long long)required, double(required) / 1048576.0);
    if (was_compressed) {
      // The decoded image covers the page-aligned span from the first segment to
      // the end of the last, so it is legitimately LARGER than the flat sum: the
      // gaps between segments are stored too. Equality here is the check that the
      // decode produced the size the exheader describes.
      const uint64_t last_end = (uint64_t(cs.seg_addr[2]) + cs.seg_size[2] + 0xFFFu) & ~uint64_t(0xFFF);
      const uint64_t span = last_end - uint64_t(cs.seg_addr[0]);
      std::printf("  stored/required %llu / %llu B = %.1f %%  (bss %u B not stored)\n",
                  (unsigned long long)stored_buf.size(), (unsigned long long)span,
                  span ? 100.0 * double(stored_buf.size()) / double(span) : 0.0,
                  cs.bss_size);
      std::printf("  decoded vs exheader page-aligned span %llu B: %s (%+lld B)\n",
                  (unsigned long long)span,
                  buf.size() == span ? "exact match" : "MISMATCH",
                  (long long)(buf.size()) - (long long)(span));
      if (buf.size() != span) r.bad("decoded size matches the exheader", "mismatch");
    } else {
      std::printf("  stored/required %.1f %%  (bss %u B not stored)\n",
                  required ? 100.0 * double(buf.size()) / double(required) : 0.0,
                  cs.bss_size);
    }
  } else {
    r.warn("exheader code set info", "unreadable, no size cross-check");
  }

  std::printf("  --- ARM sanity (gate: AL >= 60 %%, >= 1000 prologues/MiB) ---\n");
  const double prologues_per_mib =
      buf.empty() ? 0.0 : double(m.prologues) * 1048576.0 / double(buf.size());
  auto fact = [&](const char* what, const std::string& detail, bool ok) {
    if (ok)
      r.ok(what, detail);
    else
      r.bad(what, detail);
  };
  fact("words with cond == 0xE",
       [&] {
         char b[64];
         std::snprintf(b, sizeof b, "%.2f %% (uniform random 6.25 %%)",
                       m.al_fraction * 100.0);
         return std::string(b);
       }(),
       m.al_fraction >= 0.60);
  fact("STMDB sp!,{...,lr} prologues",
       [&] {
         char b[64];
         std::snprintf(b, sizeof b, "%zu (%.0f per MiB)", m.prologues,
                       prologues_per_mib);
         return std::string(b);
       }(),
       prologues_per_mib >= 1000.0);
  // The rest is reported, not gated: the verdict must be exactly the two
  // criteria, or a fixture cannot tell PASS and FAIL apart cleanly.
  std::printf("  info  BX lr epilogues          %zu\n", m.epilogues);
  // Thumb would dodge the cond test, so it gets its own number: real Thumb code
  // beats chance on push/pop halfwords, noise sits at or below it.
  std::printf("  info  Thumb B5xx/BDxx          %zu/%zu (chance %.0f)\n", m.thumb_push,
              m.thumb_pop, double(buf.size() / 2) / 256.0);
  std::printf("  info  printable runs >= 8 B    %zu (0 = no rodata strings)\n",
              m.printable_runs);
  std::printf("  info  byte entropy             %.2f bits/byte, %zu distinct "
              "(code ~6.0-6.5, compressed ~7.99)\n",
              m.entropy, m.defined_bytes);

  // Codec table: a documented 3DS payload codec leaves a signature. Their
  // absence is the cheapest falsification of "it is compressed".
  std::printf("  --- documented codec signatures ---\n");
  bool any_sig = false;
  auto sig = [&](const char* name, bool present, const char* how) {
    std::printf("  %-6s %-22s %s\n", present ? "HIT" : "none", name, how);
    any_sig = any_sig || present;
  };
  if (was_compressed)
    std::printf("  n/a            codec is identified by the exheader flag, not by "
                "a magic: LZrev carries its header as a FOOTER\n");
  sig("BLZ", buf.size() > 8 && std::memcmp(&buf[4], "BLZ", 3) == 0, "magic at +4");
  sig("LZ10 / LZ11", !buf.empty() && (buf[0] == 0x10 || buf[0] == 0x11),
      "type byte at +0");
  sig("Yaz0", buf.size() > 4 && std::memcmp(buf.data(), "Yaz0", 4) == 0, "magic at +0");
  sig("LZ4 frame", buf.size() > 4 && u32le(buf.data()) == 0x184D2204u, "magic at +0");
  sig("zlib", buf.size() > 2 && buf[0] == 0x78 && buf[1] == 0x9c, "0x78 0x9c at +0");
  sig("gzip", buf.size() > 2 && buf[0] == 0x1f && buf[1] == 0x8b, "0x1f 0x8b at +0");
  if (!any_sig) std::printf("  => no documented 3DS codec header on this payload\n");

  if (scan) {
    const SweepResult s = sweep_media(f, fs::file_size(path));
    std::printf("  --- whole-media sweep, every 2 KiB window ---\n");
    std::printf("  %zu windows, best AL %.2f %% at 0x%08llx\n", s.windows,
                s.max_al * 100.0, (unsigned long long)s.max_off);
    std::printf("  %zu window(s) with AL >= 60 %%, %zu with AL >= 60 %% AND a "
                "prologue density of code\n",
                s.al_strong, s.code_like);
    if (s.al_strong > s.code_like && s.al_only_off)
      std::printf("  => AL-only windows are asset data, not code: first at "
                  "0x%08llx, 0 prologues\n",
                  (unsigned long long)s.al_only_off);
    if (s.run_windows)
      std::printf("  longest contiguous code-like run: %zu window(s) (%.1f KiB) "
                  "at 0x%08llx\n",
                  s.run_windows, double(s.run_windows) * 2.0,
                  (unsigned long long)s.run_off);
    if (s.code_like == 0 && s.windows > 0)
      std::printf("  => no ARM code function layout anywhere in this container\n");
    else if (s.code_like > 0)
      std::printf("  => code-like layout present at 0x%08llx - check what that is\n",
                  (unsigned long long)s.max_off);
  }

  std::fclose(f);
  const bool arm_code = m.al_fraction >= 0.60 && prologues_per_mib >= 1000.0;
  std::printf("VERDICT: .code %s\n",
              arm_code ? "looks like an ARM program image"
                       : "is NOT an ARM program image - do not recompile it");
  std::printf("RESULT: %s\n", arm_code ? "PASS" : "FAIL");
  return arm_code ? 0 : 1;
}

// A raw blob: no container, no offsets, no name. Measures a decoded image inside
// an arbitrary blob and locates the longest contiguous code-like run.
int cmd_raw(const char* path, bool scan) {
  std::printf("romtool raw %s\n", path);
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) {
    std::printf("FAIL: not a regular file: %s\nRESULT: FAIL\n", path);
    return 1;
  }
  std::FILE* f = std::fopen(path, "rb");
  if (!f) {
    std::printf("FAIL: cannot open %s\nRESULT: FAIL\n", path);
    return 1;
  }
  const uint64_t bytes = fs::file_size(path, ec);
  if (ec) {
    std::printf("FAIL: cannot size %s\nRESULT: FAIL\n", path);
    std::fclose(f);
    return 1;
  }
  std::vector<uint8_t> buf(static_cast<size_t>(bytes));
  const bool ok = read_at(f, 0, buf.data(), buf.size());
  if (!ok) {
    std::printf("FAIL: short read\nRESULT: FAIL\n");
    std::fclose(f);
    return 1;
  }
  const PayloadMetrics m = analyse_payload(buf);
  std::printf("  blob           %llu B (%.2f MiB)  sha256 %s\n",
              (unsigned long long)buf.size(), double(buf.size()) / 1048576.0,
              sha256_hex(buf.data(), buf.size()).c_str());
  const double prologues_per_mib =
      m.bytes ? double(m.prologues) * 1048576.0 / double(m.bytes) : 0.0;
  std::printf("  words with cond == 0xE   %.2f %% (uniform random 6.25 %%)\n",
              m.al_fraction * 100.0);
  std::printf("  STMDB sp!,{...,lr}       %zu (%.0f per MiB)\n", m.prologues,
              prologues_per_mib);
  std::printf("  byte entropy             %.2f bits/byte, %zu distinct\n",
              m.entropy, m.defined_bytes);
  if (scan) {
    const SweepResult s = sweep_media(f, bytes);
    std::printf("  --- sweep, every 2 KiB window ---\n");
    std::printf("  %zu windows, best AL %.2f %% at 0x%08llx\n", s.windows,
                s.max_al * 100.0, (unsigned long long)s.max_off);
    std::printf("  %zu window(s) with AL >= 60 %%, %zu with AL >= 60 %% AND a "
                "prologue density of code\n",
                s.al_strong, s.code_like);
    std::printf("  longest contiguous code-like run: %zu window(s) (%.1f KiB)%s\n",
                s.run_windows, double(s.run_windows) * 2.0,
                s.run_windows ? "" : " - no code found anywhere in this blob");
    if (s.run_windows)
      std::printf("  run starts at  0x%08llx\n", (unsigned long long)s.run_off);
  }
  std::fclose(f);
  // A measurement, not a verdict: exit 0 whenever the numbers were produced, so a
  // dump that holds no code is reported as 0 %, not as a tool failure.
  std::printf("RESULT: PASS\n");
  return 0;
}

int cmd_decode(const char* path, const fs::path& out) {
  std::printf("romtool decode %s\n", path);
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }
  std::vector<uint8_t> buf, stored_buf;
  bool was_compressed = false;
  std::string err;
  if (!load_code_image(f, l, &buf, &stored_buf, &was_compressed, &err)) {
    std::printf("FAIL: %s\nRESULT: FAIL\n", err.c_str());
    std::fclose(f);
    return 1;
  }
  std::fclose(f);
  std::printf("  compressed     %s\n", was_compressed ? "yes (LZrev)" : "no");
  std::printf("  stored         %zu B\n", stored_buf.size());
  std::printf("  image          %zu B  sha256 %s\n", buf.size(),
              sha256_hex(buf.data(), buf.size()).c_str());
  if (!was_compressed)
    std::printf("  note           exheader flag bit 0 is clear, so this is the "
                "stored .code written verbatim\n");

  std::error_code ec;
  fs::create_directories(out, ec);
  const fs::path dst = out / "code.image";
  std::FILE* o = std::fopen(dst.string().c_str(), "wb");
  if (!o || std::fwrite(buf.data(), 1, buf.size(), o) != buf.size()) {
    if (o) std::fclose(o);
    std::printf("FAIL: cannot write %s\nRESULT: FAIL\n", dst.string().c_str());
    return 1;
  }
  std::fclose(o);
  std::printf("  wrote          %s\n", dst.string().c_str());
  std::printf("RESULT: PASS\n");
  return 0;
}

// What build_elf made, for the CLI's summary.
struct ElfBuilt {
  bool loaded = false;  // the container parsed (load()); its failures are printed by load
  bool was_compressed = false, flat = false;
  size_t image_size = 0, seeds = 0;
  uint32_t img_base = 0, stack_size = 0;
  std::vector<ElfSegment> segs;
  std::string sha256;
  fs::path dst;
  bool write_failed = false;  // the ROM was fine, the file could not be written
};

// <out>/code.elf from the ROM's .code, decompressed, with the exheader's segments. Prints
// nothing but load()'s report lines, and those only when !quiet: the CLI's elf prints from `b`,
// the import (romcore::write_code_elf) prints nothing.
bool build_elf(const char* path, const fs::path& out, uint32_t base, bool quiet, ElfBuilt& b,
               std::string& err, const char* name = "code.elf") {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  r.quiet = quiet;
  if (!load(path, f, l, r)) {
    if (f) std::fclose(f);
    err = r.first_fail;
    return false;
  }
  b.loaded = true;

  std::vector<uint8_t> buf, stored_buf;
  bool compressed = false;
  if (!load_code_image(f, l, &buf, &stored_buf, &compressed, &err)) {
    std::fclose(f);
    return false;
  }
  b.was_compressed = compressed;  // only for an image that decoded
  b.image_size = buf.size();
  CodeSetInfo cs_probe;
  // Two halves, both required before the split says anything about this image: the
  // triples must parse, and they must come from the exheader the NCCH header
  // authenticates. An unverified split is a guess about which bytes are code.
  const bool have_cs_probe =
      parse_codeset(f, l.ncch, cs_probe) && exheader_authentic(f, l.ncch);
  std::fclose(f);

  // Segments come from the exheader. If it cannot be read, or describes something
  // the image cannot satisfy, fall back to one flat segment and SAY SO rather than
  // emit a split that does not match the bytes.
  const CodeSetInfo& cs = cs_probe;
  const bool have_cs = have_cs_probe;
  std::vector<ElfSegment>& segs = b.segs;
  const uint64_t img_base = have_cs ? cs.seg_addr[0] : base;
  b.img_base = uint32_t(img_base);
  if (have_cs && cs.seg_addr[0] == base) {
    // PF_X=1, PF_W=2, PF_R=4 - the values are the spec's, not an intuitive
    // R=1 ordering: getting these backwards maps .rodata as executable and invites
    // the analyser to disassemble it.
    static const uint32_t kFlags[3] = {5 /*R|X*/, 4 /*R*/, 6 /*R|W*/};
    static const char* const kNames[3] = {".text", ".rodata", ".data"};
    bool fits = true;
    for (int i = 0; i < 3 && fits; ++i) {
      if (cs.seg_size[i] == 0) continue;
      const uint64_t off = uint64_t(cs.seg_addr[i]) - img_base;
      const uint64_t memsz = (uint64_t(cs.seg_size[i]) + 0xFFF) & ~uint64_t(0xFFF);
      if (off + cs.seg_size[i] > buf.size()) fits = false;
      if (off + memsz > buf.size()) fits = false;
      if (fits) {
        segs.push_back({uint32_t(cs.seg_addr[i]), uint32_t(off), cs.seg_size[i],
                        uint32_t(memsz), kFlags[i], kNames[i]});
      }
    }
    // .bss has no file content: extend the writable segment's memsz instead.
    if (fits && cs.bss_size && !segs.empty()) segs.back().memsz += cs.bss_size;
    if (!fits) segs.clear();
  }
  if (segs.empty()) {
    // One segment at `img_base`, so the entry below stays inside the only segment
    // emitted. Which base that is depends on why the split failed: an exheader that
    // parsed and authenticated keeps its own code address - a `--base` that disagrees
    // with it, and triples that overrun the image, both land in this branch - while
    // `--base` is used only when no exheader address survived at all. Neither case
    // makes the bytes code, so the seed count below stays zero either way.
    segs.push_back({uint32_t(img_base), 0, uint32_t(buf.size()), uint32_t(buf.size()),
                    5, ".code"});
    b.flat = true;
  }

  std::error_code ec;
  fs::create_directories(out, ec);
  b.dst = out / name;
  // A flat fallback means the exheader could not be applied, so its stack size is not
  // trusted either: no PT_GNU_STACK, and a loader that needs one refuses the file.
  b.stack_size = b.flat ? 0 : cs.stack_size;
  if (!write_elf32_arm(b.dst, buf, uint32_t(img_base), segs, !b.flat, err, &b.seeds,
                       b.stack_size)) {
    b.write_failed = true;
    return false;
  }
  b.sha256 = sha256_hex(buf.data(), buf.size());
  return true;
}

int cmd_elf(const char* path, const fs::path& out, uint32_t base) {
  ElfBuilt b;
  std::string err;
  const bool built = build_elf(path, out, base, false, b, err);
  if (!b.loaded) {  // load() printed why, as it always has
    std::printf("RESULT: FAIL\n");
    return 1;
  }
  if (b.was_compressed)
    std::printf("  .code was LZrev-compressed; ELF built from the %zu B decoded "
                "image\n", b.image_size);
  if (b.flat)
    std::printf("  segments       one flat RX segment: the exheader's split could not "
                "be applied\n");
  if (!built) {
    std::printf("FAIL: %s\nRESULT: FAIL\n", err.c_str());
    return 1;
  }
  const std::vector<ElfSegment>& segs = b.segs;
  std::printf("wrote %s\n", b.dst.string().c_str());
  std::printf("  ELF32 LE ARM ET_EXEC, %zu x PT_LOAD\n", segs.size());
  for (const auto& sg : segs)
    std::printf("  %-8s vaddr 0x%08x  file %7u  mem %7u  %s%s%s\n", sg.name, sg.vaddr,
                sg.filesz, sg.memsz, (sg.flags & 4) ? "R" : "-",
                (sg.flags & 2) ? "W" : "-", (sg.flags & 1) ? "X" : "-");
  if (b.stack_size)
    std::printf("  stack    main thread %u B (exheader +0x1C), carried as PT_GNU_STACK\n",
                b.stack_size);
  std::printf("  entry 0x%08x (image base - the true entry is not established; the "
              "first segment %s starts at 0x%08x)\n",
              b.img_base, segs.front().name, segs.front().vaddr);
  // Zero is a finding: an analyser given no symbols falls back to heuristics, and
  // that fallback has to be a decision rather than a shrug. In the flat path the
  // decision is that there is no range known to be code, so saying "no prologue was
  // found" would be a different and false statement.
  if (b.flat)
    std::printf("  symtab         0 seeds: exheader split not applied, so no byte "
                "range is known to be code\n");
  else if (b.seeds)
    std::printf("  symtab         %zu STT_FUNC seeds from prologues in the "
                "executable segment (st_size 0 - a prologue has no length)\n",
                b.seeds);
  else
    std::printf("  symtab         0 STT_FUNC seeds - no ARM or Thumb prologue in "
                "the executable segment, nothing to seed\n");
  std::printf("  sha256 %s\n", b.sha256.c_str());
  std::printf("RESULT: PASS\n");
  return 0;
}

int cmd_extract(const char* path, const fs::path& out) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  if (!load(path, f, l, r)) { std::printf("RESULT: FAIL\n"); return 1; }

  std::error_code ec;
  fs::create_directories(out, ec);
  fs::path exefs_dir = out / "exefs";
  fs::create_directories(exefs_dir, ec);

  std::map<std::string, std::pair<uint64_t, std::string>> manifest;
  const uint64_t data = l.ncch.offset + uint64_t(l.ncch.exefs_off) * kMediaUnit + 0x200;
  for (const auto& e : l.exefs) {
    if (!in_file(l, data + e.offset, e.size)) continue;
    std::vector<uint8_t> buf(e.size);
    if (!read_at(f, data + e.offset, buf.data(), buf.size())) continue;
    std::string fn = e.name == ".code" ? "code.bin" : e.name;
    fs::path dst = exefs_dir / fn;
    std::FILE* o = std::fopen(dst.string().c_str(), "wb");
    if (!o) continue;
    std::fwrite(buf.data(), 1, buf.size(), o);
    std::fclose(o);
    manifest[fn] = {buf.size(), sha256_hex(buf.data(), buf.size())};
  }
  const RomfsTree tree = read_romfs_tree(f, l.ncch);
  std::fclose(f);

  fs::path names_file = out / "romfs-names.txt";
  std::FILE* nf = std::fopen(names_file.string().c_str(), "wb");
  if (nf) {
    for (const auto& e : tree.files)
      std::fprintf(nf, "%s\n", e.path.size() > 1 ? e.path.c_str() + 1 : e.path.c_str());
    std::fclose(nf);
  }

  // Deterministic manifest: sorted keys, no timestamps.
  fs::path mf = out / "manifest.json";
  std::FILE* m = std::fopen(mf.string().c_str(), "wb");
  if (!m) return 1;
  std::fprintf(m, "{\n  \"source_sha256_is_omitted\": true,\n  \"product_code\": \"%s\",\n",
               l.ncch.product_code.c_str());
  std::fprintf(m, "  \"program_id\": \"%016llx\",\n", (unsigned long long)l.ncch.program_id);
  std::fprintf(m, "  \"exefs\": {\n");
  size_t i = 0;
  for (const auto& [name, info] : manifest)
    std::fprintf(m, "    \"%s\": {\"size\": %llu, \"sha256\": \"%s\"}%s\n", name.c_str(),
                 (unsigned long long)info.first, info.second.c_str(),
                 ++i == manifest.size() ? "" : ",");
  std::fprintf(m, "  },\n  \"romfs\": {\"directories\": %zu, \"files\": %zu}\n}\n",
               tree.dirs_visited, tree.files.size());
  std::fclose(m);

  std::printf("extracted %zu ExeFS files -> %s\n", manifest.size(), out.string().c_str());
  for (const auto& [name, info] : manifest)
    std::printf("  %-10s %8llu B  %s\n", name.c_str(),
                (unsigned long long)info.first, info.second.c_str());
  std::printf("RESULT: PASS\n");
  return 0;
}

// ------------------------------------------------------- the import's check ---
// The container's own identifiers and hashes: NCSD magic at 0x100, partition 0
// {offset, size} in media units at 0x120; NCCH magic at +0x100, product code at
// +0x150, exheader hash at +0x160 over the exheader's first 0x400 bytes. The
// build is the ExeFS header's SHA-256 of .code (entry i's at 0x200 - 32*(i+1)),
// read from the container; verif later checks the file against it.
romcore::Kind check_header(std::FILE* f, std::string* detail, std::string* product_code,
                           std::string* build) {
  using romcore::Kind;
  uint8_t b[0x400];
  const auto got = [&](uint64_t off, size_t n) { return read_at(f, off, b, n); };
  if (!got(0x100, 4)) return Kind::cut_short;
  if (std::memcmp(b, "NCSD", 4) != 0) {
    *detail = "no NCSD header: not a 3DS card image (.cci / .3ds)";
    return Kind::not_card;
  }
  if (!got(0x120, 8)) return Kind::cut_short;
  const uint64_t ncch = uint64_t(u32le(b)) * kMediaUnit;
  if (u32le(b + 4) == 0) {
    *detail = "the card image has no game partition";
    return Kind::no_game;
  }
  if (!got(ncch + 0x100, 4)) return Kind::cut_short;
  if (std::memcmp(b, "NCCH", 4) != 0) {
    *detail = "the game partition has no NCCH header";
    return Kind::no_game;
  }
  if (!got(ncch + 0x150, 0x10)) return Kind::cut_short;
  std::string product(reinterpret_cast<const char*>(b), 0x10);
  while (!product.empty() && product.back() == '\0') product.pop_back();
  for (char& c : product)
    if (c < 0x20 || c > 0x7e) c = '?';
  *product_code = product;
  // The decryption check: the exheader hash needs no key and an encrypted dump is
  // refused here before any hash tree is read.
  uint8_t want[32];
  if (!got(ncch + 0x160, 32)) return Kind::cut_short;
  std::memcpy(want, b, 32);
  if (!got(ncch + 0x200, 0x400)) return Kind::cut_short;
  Sha256 h;
  h.update(b, 0x400);
  if (std::memcmp(h.digest().data(), want, 32) != 0) {
    *detail = "the extended header does not match its hash";
    return Kind::encrypted;
  }
  // The ExeFS header: ten 16-byte entries (name, offset, size), their hashes from 0x200 down.
  if (!got(ncch + 0x1A0, 4)) return Kind::cut_short;
  const uint64_t exefs = ncch + uint64_t(u32le(b)) * kMediaUnit;
  if (!got(exefs, 0x200)) return Kind::cut_short;
  std::string code_hex;
  for (int i = 0; i < 10; i++) {
    if (std::memcmp(b + i * 16, ".code\0\0\0", 8) != 0) continue;
    static const char* digits = "0123456789abcdef";
    for (int k = 0; k < 32; k++) {
      const uint8_t v = b[0x200 - 32 * (i + 1) + k];
      code_hex += digits[v >> 4];
      code_hex += digits[v & 15];
    }
    break;
  }
  if (code_hex.empty()) {
    *detail = "the game partition has no .code";
    return Kind::no_game;
  }
  *build = code_hex;
  return Kind::ok;
}

// The import's check (romcore::check), and with `sink` the import's copy of level 3 in the same
// pass (romcore::import_romfs): the header checks, then verif's.
romcore::Check check_rom(const char* path, romcore::ProgressFn fn, void* ctx,
                         Level3Sink* sink = nullptr) {
  using romcore::Kind;
  romcore::Check c;
  std::FILE* f = std::fopen(path, "rb");
  if (!f) {
    c.kind = Kind::unreadable;
    c.detail = std::strerror(errno);
    return c;
  }
  c.kind = check_header(f, &c.detail, &c.product_code, &c.build);
  if (c.kind == Kind::cut_short) c.detail = "the file ends inside a header";
  if (c.kind != Kind::ok) {
    std::fclose(f);
    return c;
  }
  std::fclose(f);
  Loaded l;
  Report r;
  r.quiet = true;
  f = nullptr;
  if (!load(path, f, l, r)) {
    if (f) std::fclose(f);
    c.kind = Kind::verif;
    c.detail = r.first_fail;
    return c;
  }
  Progress progress;
  progress.fn = fn;
  progress.ctx = ctx;
  // The sink only once the small checks passed (verify_loaded runs the hash tree last).
  verify_loaded(f, l, r, &progress, sink);
  if (progress.stopped) {
    std::fclose(f);
    c.kind = Kind::stopped;
    c.detail = "stopped by the caller";
    return c;
  }
  if (sink != nullptr && !sink->error.empty()) {
    std::fclose(f);
    c.kind = Kind::write;
    c.detail = "cannot write the copy: " + sink->error;
    return c;
  }
  if (r.fails != 0) {
    std::fclose(f);
    c.kind = Kind::verif;
    c.detail = r.first_fail;
    return c;
  }
  const bool ranged = romfs_level3(f, l, &c.romfs_offset, &c.romfs_size);
  std::fclose(f);
  if (!ranged) {
    c.kind = Kind::verif;
    c.detail = "RomFS header: IVFC header unreadable";
  }
  return c;
}

// fsync of a file or a directory by path; false with errno's words in *err.
bool sync_path(const fs::path& p, int flags, std::string* err) {
  const int fd = ::open(p.c_str(), flags | O_CLOEXEC);
  if (fd < 0) {
    *err = p.filename().string() + ": " + std::strerror(errno);
    return false;
  }
  const bool ok = ::fsync(fd) == 0;
  if (!ok) *err = p.filename().string() + ": " + std::strerror(errno);
  ::close(fd);
  return ok;
}

romcore::Check import_rom(const char* path, const char* out_dir, romcore::ProgressFn fn,
                          void* ctx) {
  using romcore::Kind;
  const fs::path dir(out_dir);
  const fs::path romfs = dir / "romfs.bin", romfs_part = dir / "romfs.bin.part";
  const fs::path elf = dir / "code.elf", elf_part = dir / "code.elf.part";
  // Nothing of an earlier import survives, whole or half: the caller's stamp is gone with it.
  const auto clear = [&] {
    std::error_code ec;
    for (const fs::path& p : {romfs, romfs_part, elf, elf_part}) fs::remove(p, ec);
  };
  const auto refuse = [&](Kind k, const std::string& why) {
    clear();
    romcore::Check c;
    c.kind = k;
    c.detail = why;
    return c;
  };
  clear();
  Level3Sink sink;
  sink.fd = ::open(romfs_part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (sink.fd < 0) return refuse(Kind::write, "romfs.bin.part: " + std::string(std::strerror(errno)));
  romcore::Check c = check_rom(path, fn, ctx, &sink);
  const bool synced = c.kind == Kind::ok && ::fsync(sink.fd) == 0;
  std::string sync_error = synced ? "" : std::strerror(errno);
  const bool closed = ::close(sink.fd) == 0;
  if (synced && !closed) sync_error = std::strerror(errno);
  if (c.kind != Kind::ok) return refuse(c.kind, c.detail);
  if (!synced || !closed) return refuse(Kind::write, "romfs.bin.part: " + sync_error);
  struct stat st;
  if (::stat(romfs_part.c_str(), &st) != 0 || uint64_t(st.st_size) != c.romfs_size)
    return refuse(Kind::write, "romfs.bin.part is not the size of level 3");

  ElfBuilt b;
  std::string err;
  // 0x00100000: the 3DS's code address, `romtool elf`'s default --base.
  if (!build_elf(path, dir, 0x00100000, true, b, err, "code.elf.part"))
    return refuse(b.write_failed ? Kind::write : Kind::verif, "code.elf: " + err);
  if (!sync_path(elf_part, O_RDONLY, &err)) return refuse(Kind::write, err);
  std::error_code ec;
  fs::rename(elf_part, elf, ec);
  if (!ec) fs::rename(romfs_part, romfs, ec);
  if (ec) return refuse(Kind::write, "rename: " + ec.message());
  if (!sync_path(dir, O_RDONLY | O_DIRECTORY, &err)) return refuse(Kind::write, err);
  c.romfs_offset = 0;  // the range is now the whole of romfs.bin
  return c;
}

// romtool check <rom>: the import's check from the command line (tests/romtool).
int cmd_check(const char* path) {
  const romcore::Check c = check_rom(path, nullptr, nullptr);
  if (c.kind != romcore::Kind::ok) {
    std::printf("CHECK: %s %s\n", romcore::kind_name(c.kind), c.detail.c_str());
    return 1;
  }
  std::printf("CHECK: ok %s:0x%llx:0x%llx\n", path, (unsigned long long)c.romfs_offset,
              (unsigned long long)c.romfs_size);
  return 0;
}

// romtool import <rom> --out DIR: the app's import from the command line. Prints
// "IMPORT: ok <size> <product_code>" or "IMPORT: <kind> <detail>".
int cmd_import(const char* path, const char* out) {
  std::error_code ec;
  fs::create_directories(out, ec);
  const romcore::Check c = import_rom(path, out, nullptr, nullptr);
  if (c.kind != romcore::Kind::ok) {
    std::printf("IMPORT: %s %s\n", romcore::kind_name(c.kind), c.detail.c_str());
    return 1;
  }
  std::printf("IMPORT: ok %llu %s\n", (unsigned long long)c.romfs_size, c.product_code.c_str());
  return 0;
}

// romtool selftest: the hashes against FIPS 180-4's examples (the "abc" and the two-block
// message of its appendix, and one million "a"), the engine in use against the portable code
// on lengths around the block size, and which engine that is.
int cmd_selftest() {
  int fails = 0;
  const auto hash = [](const std::string& m, bool portable) {
    Sha256 h(portable);
    h.update(reinterpret_cast<const uint8_t*>(m.data()), m.size());
    const auto d = h.digest();
    return hex(d.data(), d.size());
  };
  const std::string million(1000000, 'a');
  const struct { const std::string msg; const char* want; } vectors[] = {
      {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
      {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
       "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
      {million, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"},
  };
  for (const auto& v : vectors)
    for (bool portable : {true, false})
      if (hash(v.msg, portable) != v.want) {
        std::printf("FAIL: sha256 (%s) of a %zu-byte example\n",
                    portable ? "portable" : sha256_engine(), v.msg.size());
        ++fails;
      }
  std::string m;
  for (size_t n = 0; n <= 300; ++n) {
    if (hash(m, true) != hash(m, false)) {
      std::printf("FAIL: the %s engine and the portable code differ at %zu bytes\n",
                  sha256_engine(), n);
      ++fails;
      break;
    }
    m += char(n * 31 + 7);
  }
  // Pieces of uneven size into one hash give the digest of the whole.
  Sha256 split;
  for (size_t at = 0, step = 1; at < million.size(); at += step, step = step * 3 % 977 + 1)
    split.update(reinterpret_cast<const uint8_t*>(million.data()) + at,
                 std::min(step, million.size() - at));
  const auto d = split.digest();
  if (hex(d.data(), d.size()) != vectors[2].want) {
    std::printf("FAIL: sha256 of one million \"a\" in uneven pieces\n");
    ++fails;
  }
  std::printf("sha256 engine: %s\n", sha256_engine());
  std::printf("SELFTEST: %s\n", fails == 0 ? "PASS" : "FAIL");
  return fails == 0 ? 0 : 1;
}

}  // namespace

namespace romcore {

const char* kind_name(Kind k) {
  switch (k) {
    case Kind::ok: return "ok";
    case Kind::unreadable: return "unreadable";
    case Kind::cut_short: return "cut_short";
    case Kind::not_card: return "not_card";
    case Kind::no_game: return "no_game";
    case Kind::encrypted: return "encrypted";
    case Kind::verif: return "verif";
    case Kind::stopped: return "stopped";
    case Kind::write: return "write";
  }
  return "?";
}

Check check(const char* path, ProgressFn progress, void* ctx) {
  return check_rom(path, progress, ctx);
}

Check identify(const char* path) {
  Check c;
  std::FILE* f = std::fopen(path, "rb");
  if (!f) {
    c.kind = Kind::unreadable;
    c.detail = std::strerror(errno);
    return c;
  }
  c.kind = check_header(f, &c.detail, &c.product_code, &c.build);
  if (c.kind == Kind::cut_short) c.detail = "the file ends inside a header";
  std::fclose(f);
  return c;
}

Check import_romfs(const char* rom, const char* out_dir, ProgressFn progress, void* ctx) {
  return import_rom(rom, out_dir, progress, ctx);
}

bool write_code_elf(const char* path, const char* out_dir, std::string* err) {
  ElfBuilt b;
  std::string e;
  // 0x00100000: the 3DS's code address, `romtool elf`'s default --base.
  if (build_elf(path, out_dir, 0x00100000, true, b, e)) return true;
  if (err) *err = e;
  return false;
}

bool read_exefs_file(const char* path, const char* name, uint32_t max_size, std::string* out,
                     std::string* err) {
  std::FILE* f = nullptr;
  Loaded l;
  Report r;
  r.quiet = true;
  std::string e;
  if (!load(path, f, l, r)) {
    e = r.first_fail;
  } else {
    const ExefsEntry* hit = nullptr;
    for (const auto& x : l.exefs)
      if (x.name == name) hit = &x;
    const uint64_t data = l.ncch.offset + uint64_t(l.ncch.exefs_off) * kMediaUnit + 0x200;
    if (!hit) {
      e = std::string("no ") + name + " in ExeFS";
    } else if (hit->size > max_size) {
      e = std::string(name) + " is " + std::to_string(hit->size) + " bytes, more than " +
          std::to_string(max_size);
    } else if (!in_file(l, data + hit->offset, hit->size)) {
      e = std::string(name) + " reaches past the end of the file";
    } else {
      out->assign(hit->size, '\0');
      if (!read_at(f, data + hit->offset, out->data(), hit->size)) {
        out->clear();
        e = std::string(name) + " cannot be read";
      }
    }
  }
  if (f) std::fclose(f);
  if (e.empty()) return true;
  if (err) *err = e;
  return false;
}

}  // namespace romcore

#ifndef ROMTOOL_NO_MAIN
int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "selftest") return cmd_selftest();
  if (argc < 3) {
    std::fprintf(stderr,
                 "usage:\n"
                 "  romtool verif   <rom.cci>\n"
                 "  romtool check   <rom.cci>   the app's import check: CHECK: <kind> ...\n"
                 "  romtool import  <rom.cci> --out DIR   the app's import: romfs.bin, code.elf\n"
                 "  romtool selftest            sha256 against FIPS 180-4's examples\n"
                 "  romtool list    <rom.cci> [--json]\n"
                 "  romtool extract <rom.cci> --out DIR\n"
                 "  romtool elf     <rom.cci> --out DIR [--base 0x00100000]\n"
                 "  romtool payload <rom.cci> [--scan]\n"
                 "  romtool tree    <rom.cci> [--limit N]\n"
                 "  romtool get     <rom.cci> <romfs-path> --out FILE\n"
                 "  romtool romfs-range <rom.cci>\n"
                 "  romtool raw     <blob> [--scan]\n"
                 "  romtool decode  <rom.cci> --out DIR\n");
    return 2;
  }
  std::string cmd = argv[1];
  if (cmd == "verif") return cmd_verif(argv[2]);
  if (cmd == "check") return cmd_check(argv[2]);
  if (cmd == "import") {
    for (int i = 3; i + 1 < argc; ++i)
      if (std::string(argv[i]) == "--out") return cmd_import(argv[2], argv[i + 1]);
    std::fprintf(stderr, "usage: romtool import <rom.cci> --out DIR\n");
    return 2;
  }
  if (cmd == "payload") {
    bool scan = false;
    for (int i = 3; i < argc; ++i)
      if (std::string(argv[i]) == "--scan") scan = true;
    return cmd_payload(argv[2], scan);
  }
  if (cmd == "decode") {
    if (argc < 4) {
      std::fprintf(stderr, "usage: romtool decode <rom.cci> --out DIR\n");
      return 2;
    }
    for (int i = 3; i + 1 < argc; ++i)
      if (std::string(argv[i]) == "--out") return cmd_decode(argv[2], argv[i + 1]);
    std::fprintf(stderr, "usage: romtool decode <rom.cci> --out DIR\n");
    return 2;
  }
  if (cmd == "raw") {
    bool scan = false;
    for (int i = 3; i < argc; ++i)
      if (std::string(argv[i]) == "--scan") scan = true;
    return cmd_raw(argv[2], scan);
  }
  if (cmd == "list") {
    bool json = argc > 3 && std::string(argv[3]) == "--json";
    return cmd_list(argv[2], json);
  }
  if (cmd == "tree") {
    size_t limit = 10;
    for (int i = 3; i + 1 < argc; ++i)
      if (std::string(argv[i]) == "--limit")
        limit = size_t(std::strtoul(argv[i + 1], nullptr, 0));
    return cmd_tree(argv[2], limit);
  }
  if (cmd == "get") {
    if (argc < 4) {
      std::fprintf(stderr, "usage: romtool get <rom.cci> <romfs-path> --out FILE\n");
      return 2;
    }
    fs::path out = "build/import/file.bin";
    for (int i = 4; i + 1 < argc; ++i)
      if (std::string(argv[i]) == "--out") out = argv[i + 1];
    return cmd_get(argv[2], argv[3], out);
  }
  if (cmd == "romfs-range") return cmd_romfs_range(argv[2]);
  if (cmd == "elf") {
    fs::path out = "build/import";
    uint32_t base = 0x00100000;
    for (int i = 3; i + 1 < argc; ++i) {
      std::string a = argv[i];
      if (a == "--out") out = argv[i + 1];
      if (a == "--base") base = uint32_t(std::strtoul(argv[i + 1], nullptr, 0));
    }
    return cmd_elf(argv[2], out, base);
  }
  if (cmd == "extract") {
    fs::path out = "build/import";
    for (int i = 3; i + 1 < argc; ++i)
      if (std::string(argv[i]) == "--out") out = argv[i + 1];
    return cmd_extract(argv[2], out);
  }
  std::fprintf(stderr, "unknown command: %s\n", cmd.c_str());
  return 2;
}
#endif  // ROMTOOL_NO_MAIN
