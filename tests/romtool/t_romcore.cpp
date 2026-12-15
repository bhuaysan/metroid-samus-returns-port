// romtool's core as the app's import uses it (romtool/src/romcore.h): built from
// romtool.cpp with -DROMTOOL_NO_MAIN and the app's -fno-exceptions -fno-rtti, so
// the core compiles the way the app will compile it.
// Usage: t_romcore <card.cci> <bad-merkle card.cci> <romfs-range line of card.cci> <scratch dir>
// <code.elf that `romtool elf` wrote for card.cci> <other-product card.cci>
// <bad-exefs card.cci> <card.cci with its last level-3 byte changed>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "romcore.h"

namespace {

int fails = 0;

void expect(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", what);
  if (!ok) ++fails;
}

struct Seen {
  int calls = 0;
  uint64_t last = 0, total = 0;
  bool monotonic = true, same_total = true;
  int stop_after = -1;  // return false on this call (counted from 1); -1: never
};

bool on_progress(void* ctx, uint64_t done, uint64_t total) {
  Seen& s = *static_cast<Seen*>(ctx);
  if (s.calls > 0 && done <= s.last) s.monotonic = false;
  if (s.calls > 0 && total != s.total) s.same_total = false;
  s.last = done;
  s.total = total;
  ++s.calls;
  return s.calls != s.stop_after;
}

std::vector<char> slurp(const std::string& path) {
  std::vector<char> v;
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return v;
  char buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) v.insert(v.end(), buf, buf + n);
  std::fclose(f);
  return v;
}

bool exists(const std::string& p) {
  std::error_code ec;
  return std::filesystem::exists(p, ec);
}

// None of the import's four files is in dir.
bool nothing_left(const std::string& dir) {
  for (const char* n : {"/romfs.bin", "/romfs.bin.part", "/code.elf", "/code.elf.part"})
    if (exists(dir + n)) return false;
  return true;
}

void put(const std::string& path, const char* text) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (f) std::fputs(text, f), std::fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 9) {
    std::fprintf(stderr, "usage: t_romcore <card.cci> <bad.cci> <range> <scratch> <code.elf> "
                         "<other.cci> <bad-exefs.cci> <bad-l3.cci>\n");
    return 2;
  }
  const char *good = argv[1], *bad = argv[2];
  const std::string range = argv[3], scratch = argv[4];

  // A good image: ok, the range romfs-range prints, and progress up to the whole tree.
  Seen seen;
  const romcore::Check c = romcore::check(good, on_progress, &seen);
  expect(c.kind == romcore::Kind::ok, "check accepts the synthetic card fixture");
  expect(c.product_code == "SYNTHETIC1",
         "check reads the product code from the container");
  // The build's identifier is the ExeFS header's SHA-256 of .code, read from the container.
  expect(c.build.size() == 64 && c.build.find_first_not_of("0123456789abcdef") == std::string::npos,
         "check names the build by the container's .code hash (64 lowercase hex digits)");
  // identify: the header checks alone - the same kind, product code and build, no range.
  const romcore::Check id = romcore::identify(good);
  expect(id.kind == romcore::Kind::ok && id.product_code == "SYNTHETIC1" && id.build == c.build &&
             id.romfs_offset == 0 && id.romfs_size == 0,
         "identify names the product code and build check names, without a range");
  const romcore::Check other = romcore::identify(argv[6]);
  expect(other.kind == romcore::Kind::ok && other.product_code == "OTHERCODE1" &&
             other.build == c.build,
         "identify reads another product code and the same build from the container");
  expect(romcore::identify(argv[8]).kind == romcore::Kind::ok,
         "identify reads headers only: a changed RomFS level 3 block passes it (check refuses it)");
  expect(romcore::identify((scratch + "/no-such.cci").c_str()).kind == romcore::Kind::unreadable,
         "identify names a missing file unreadable");
  char line[1200];
  std::snprintf(line, sizeof line, "%s:0x%llx:0x%llx", good, (unsigned long long)c.romfs_offset,
                (unsigned long long)c.romfs_size);
  expect(range == line, "check's range is the one romfs-range prints");
  expect(seen.calls > 1, "progress is reported more than once");
  expect(seen.monotonic && seen.same_total, "progress only grows, against one total");
  expect(seen.calls > 0 && seen.last == seen.total, "progress ends at its total");

  // Stopped by the callback on its second report: kind stopped, not ok and not verif.
  Seen stop;
  stop.stop_after = 2;
  const romcore::Check s = romcore::check(good, on_progress, &stop);
  expect(s.kind == romcore::Kind::stopped, "a callback that returns false stops the check");
  expect(stop.calls == 2, "no report after the stop");

  // A damaged RomFS: verif, named; and no callback still checks the whole tree.
  const romcore::Check b = romcore::check(bad, nullptr, nullptr);
  expect(b.kind == romcore::Kind::verif && b.detail.find("merkle") != std::string::npos,
         "a changed RomFS byte is refused as verif, by the merkle chain");
  const romcore::Check none = romcore::check((scratch + "/no-such.cci").c_str());
  expect(none.kind == romcore::Kind::unreadable, "a missing file is unreadable");
  expect(std::strcmp(romcore::kind_name(romcore::Kind::cut_short), "cut_short") == 0 &&
             std::strcmp(romcore::kind_name(romcore::Kind::not_card), "not_card") == 0,
         "kind names are stable");

  // code.elf: the bytes `romtool elf` writes.
  std::string err;
  const bool wrote = romcore::write_code_elf(good, scratch.c_str(), &err);
  expect(wrote, "write_code_elf writes code.elf");
  if (!wrote) std::printf("      %s\n", err.c_str());
  const std::vector<char> mine = slurp(scratch + "/code.elf"), cli = slurp(argv[5]);
  expect(!mine.empty() && mine == cli, "write_code_elf's code.elf is romtool elf's, byte for byte");
  const bool refused = !romcore::write_code_elf((scratch + "/no-such.cci").c_str(),
                                                scratch.c_str(), &err) && !err.empty();
  expect(refused, "write_code_elf refuses a missing ROM with a reason");

  // The import (import_romfs): one pass, romfs.bin is the range byte for byte, code.elf is
  // `romtool elf`'s, nothing .part left; progress as check()'s.
  namespace fs = std::filesystem;
  const std::string imp = scratch + "/import";
  fs::remove_all(imp);
  fs::create_directories(imp);
  Seen ip;
  const romcore::Check i = romcore::import_romfs(good, imp.c_str(), on_progress, &ip);
  expect(i.kind == romcore::Kind::ok, "import_romfs accepts the fixture");
  if (i.kind != romcore::Kind::ok) std::printf("      %s %s\n", romcore::kind_name(i.kind), i.detail.c_str());
  expect(i.romfs_offset == 0 && i.romfs_size == c.romfs_size,
         "the import's range is the whole romfs.bin, check()'s size");
  const std::vector<char> rom = slurp(good), copy = slurp(imp + "/romfs.bin");
  expect(copy.size() == c.romfs_size && c.romfs_offset + c.romfs_size <= rom.size() &&
             std::equal(copy.begin(), copy.end(), rom.begin() + long(c.romfs_offset)),
         "romfs.bin is the ROM's level 3, byte for byte");
  expect(slurp(imp + "/code.elf") == cli, "the import's code.elf is romtool elf's, byte for byte");
  expect(!exists(imp + "/romfs.bin.part") && !exists(imp + "/code.elf.part"), "no .part is left");
  expect(ip.calls > 1 && ip.monotonic && ip.same_total && ip.last == ip.total &&
             ip.total == seen.total,
         "the import's progress grows to check()'s total");

  // Refusals leave nothing, an earlier import's files included: a changed RomFS block (verif,
  // found while level 3 is copied or before), an ExeFS hash that fails (refused before any
  // byte is copied), a stop, a missing ROM.
  struct { const char* rom; romcore::Kind kind; int stop_after; const char* what; } refusals[] = {
      {bad, romcore::Kind::verif, -1, "a changed RomFS block is refused as verif, nothing left"},
      {argv[7], romcore::Kind::verif, -1, "a failed ExeFS hash is refused as verif, nothing left"},
      {argv[8], romcore::Kind::verif, -1,
       "a level-3 byte changed is refused while copying, its .part deleted"},
      {good, romcore::Kind::stopped, 2, "a stop on the second report leaves nothing"},
      {"/no/such.cci", romcore::Kind::unreadable, -1, "a missing ROM is unreadable, nothing left"},
  };
  for (const auto& r : refusals) {
    put(imp + "/romfs.bin", "earlier");
    put(imp + "/code.elf", "earlier");
    put(imp + "/romfs.bin.part", "half");
    Seen sp;
    sp.stop_after = r.stop_after;
    const romcore::Check x = romcore::import_romfs(r.rom, imp.c_str(), on_progress, &sp);
    expect(x.kind == r.kind && nothing_left(imp), r.what);
    if (x.kind != r.kind) std::printf("      got %s %s\n", romcore::kind_name(x.kind), x.detail.c_str());
  }
  // A ROM refused by its ExeFS is refused before level 3: no progress past the small layers.
  Seen ex;
  romcore::import_romfs(argv[7], imp.c_str(), on_progress, &ex);
  expect(ex.calls == 0, "a failed ExeFS hash stops before the hash tree is read");
  // An out_dir that cannot be written: kind write, the ROM is not blamed.
  const romcore::Check w =
      romcore::import_romfs(good, (scratch + "/no-such-dir/x").c_str(), nullptr, nullptr);
  expect(w.kind == romcore::Kind::write && std::strcmp(romcore::kind_name(w.kind), "write") == 0,
         "an output directory that cannot be written is kind write");

  std::printf("ROMCORE: %s\n", fails == 0 ? "PASS" : "FAIL");
  return fails == 0 ? 0 : 1;
}
