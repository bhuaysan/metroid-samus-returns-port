// import_cache.h: the BananaOS import of the player's dump.
#include "import_cache.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace import_cache {

namespace {

// The stamp's first line; a stamp of another version is an import to redo.
constexpr const char kStampHead[] = "msr-import 1";

// The European release is the only title this port supports (README.md; docs/titles/msr.md
// section 9: product code CTR-P-A9AP). Another game or region is refused by name.
constexpr const char kProductCode[] = "CTR-P-A9AP";

// One line for the player: what is wrong in words, then romcore's detail. A detail that quotes
// hashes read from the dump ("expected <hex> got <hex>") is cut there, as app/jni/import.cpp
// cuts it (no ROM-derived bytes in logs, AGENTS.md section 1).
std::string words(const romcore::Check& c) {
  using romcore::Kind;
  const char* w = "";
  switch (c.kind) {
    case Kind::ok: w = "ok"; break;
    case Kind::unreadable: w = "the file cannot be read"; break;
    case Kind::cut_short: w = "the file is cut short"; break;
    case Kind::not_card: w = "not a 3DS card image (.cci or .3ds)"; break;
    case Kind::no_game: w = "the card image holds no game"; break;
    case Kind::encrypted: w = "an encrypted dump: MSR needs a decrypted .cci or .3ds"; break;
    case Kind::verif: w = "the dump is damaged"; break;
    case Kind::stopped: w = "the import was stopped"; break;
    case Kind::write: w = "the import could not be written"; break;
  }
  std::string d = c.detail;
  if (const size_t at = d.find(" expected "); at != std::string::npos) d.resize(at);
  for (char& ch : d)
    if (ch == '\n' || ch == '\r') ch = ' ';
  return d.empty() ? std::string(w) : std::string(w) + " (" + d + ")";
}

struct Stat {
  uint64_t size = 0;
  int64_t sec = 0, nsec = 0;
  bool operator==(const Stat& o) const { return size == o.size && sec == o.sec && nsec == o.nsec; }
};

bool stat_of(const char* path, Stat* s) {
  struct stat st;
  if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
  s->size = uint64_t(st.st_size);
  s->sec = int64_t(st.st_mtim.tv_sec);
  s->nsec = int64_t(st.st_mtim.tv_nsec);
  return true;
}

bool regular(const std::string& path) {
  struct stat st;
  return lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool sync_fd_path(const std::string& path, int flags) {
  const int fd = open(path.c_str(), flags | O_CLOEXEC);
  if (fd < 0) return false;
  const bool ok = fsync(fd) == 0;
  close(fd);
  return ok;
}

// The stamp's fields; false when it is missing, of another version or malformed.
bool read_stamp(const std::string& path, Stat* s, uint64_t* off, uint64_t* size) {
  FILE* f = fopen(path.c_str(), "re");
  if (f == nullptr) return false;
  char head[64] = "";
  unsigned long long sz = 0, o = 0, n = 0;
  long long sec = 0, nsec = 0;
  const bool ok = fgets(head, sizeof head, f) != nullptr &&
                  strncmp(head, kStampHead, sizeof kStampHead - 1) == 0 &&
                  head[sizeof kStampHead - 1] == '\n' &&
                  fscanf(f, "size %llu\nmtime %lld %lld\nromfs %llu %llu\n", &sz, &sec, &nsec, &o,
                         &n) == 5 && n > 0;
  fclose(f);
  if (!ok) return false;
  s->size = sz, s->sec = sec, s->nsec = nsec, *off = o, *size = n;
  return true;
}

std::string spec(const std::string& rom, uint64_t off, uint64_t size) {
  return rom + ":" + std::to_string(off) + ":" + std::to_string(size);
}

}  // namespace

Result identify(const char* rom) {
  Result r;
  const romcore::Check c = romcore::identify(rom);
  if (c.kind != romcore::Kind::ok) {
    r.why = words(c);
    return r;
  }
  if (c.product_code != kProductCode) {
    r.why = "not Metroid: Samus Returns (European version)";
    return r;
  }
  r.ok = true;
  r.build = c.build;
  r.product = c.product_code;
  return r;
}

Result prepare(const char* rom_in, const char* root, romcore::ProgressFn progress, void* ctx) {
  Result r;
  char abs[PATH_MAX];
  if (realpath(rom_in, abs) == nullptr) {
    r.why = std::string("the file cannot be read (") + strerror(errno) + ")";
    return r;
  }
  const std::string rom = abs;
  // The guest's --romfs is <file>:<offset>:<size>: a colon in the path would split it (exFAT
  // allows none; another file system might).
  if (rom.find(':') != std::string::npos) {
    r.why = "the dump's path holds a ':'; rename the file or its folder";
    return r;
  }
  Stat before;
  if (!stat_of(rom.c_str(), &before)) {
    r.why = "the file cannot be read (not a regular file)";
    return r;
  }
  Result id = identify(rom.c_str());
  if (!id.ok) return id;
  r.build = id.build;
  r.product = id.product;
  r.dir = std::string(root) + "/" + r.build;
  const std::string stamp = r.dir + "/rom.txt", elf = r.dir + "/code.elf";
  Stat was;
  uint64_t off = 0, size = 0;
  if (read_stamp(stamp, &was, &off, &size) && was == before && regular(elf)) {
    r.ok = r.reused = true;
    r.romfs = spec(rom, off, size);
    return r;
  }
  if (mkdir(r.dir.c_str(), 0755) != 0 && errno != EEXIST) {
    r.why = "the import could not be written (" + r.dir + ": " + strerror(errno) + ")";
    return r;
  }
  // From here the cache is not complete until the new stamp is renamed in.
  if (unlink(stamp.c_str()) != 0 && errno != ENOENT) {
    r.why = "the import could not be written (" + stamp + ": " + strerror(errno) + ")";
    return r;
  }
  const romcore::Check c = romcore::check(rom.c_str(), progress, ctx);
  if (c.kind != romcore::Kind::ok) {
    r.why = words(c);
    return r;
  }
  if (c.product_code != kProductCode) {
    r.why = "not Metroid: Samus Returns (European version)";
    return r;
  }
  if (c.build != r.build) {  // the file was replaced between the two reads
    r.why = "the dump changed while it was imported; start it again";
    return r;
  }
  // code.elf: written into a directory of its own, then renamed over the old one.
  const std::string part = r.dir + "/import.part";
  std::string err;
  unlink((part + "/code.elf").c_str());
  rmdir(part.c_str());
  if (mkdir(part.c_str(), 0755) != 0 || !romcore::write_code_elf(rom.c_str(), part.c_str(), &err) ||
      !sync_fd_path(part + "/code.elf", O_RDONLY) ||
      rename((part + "/code.elf").c_str(), elf.c_str()) != 0) {
    if (err.empty()) err = strerror(errno);
    unlink((part + "/code.elf").c_str());
    rmdir(part.c_str());
    r.why = "the import could not be written (code.elf: " + err + ")";
    return r;
  }
  rmdir(part.c_str());
  Stat after;
  if (!stat_of(rom.c_str(), &after) || !(after == before)) {
    r.why = "the dump changed while it was imported; start it again";
    return r;
  }
  const std::string stamp_part = stamp + ".part";
  FILE* f = fopen(stamp_part.c_str(), "we");
  bool wrote = f != nullptr &&
               fprintf(f, "%s\nsize %llu\nmtime %lld %lld\nromfs %llu %llu\nproduct %s\n",
                       kStampHead, (unsigned long long)before.size, (long long)before.sec,
                       (long long)before.nsec, (unsigned long long)c.romfs_offset,
                       (unsigned long long)c.romfs_size, c.product_code.c_str()) > 0;
  if (f != nullptr) {
    wrote = fflush(f) == 0 && fsync(fileno(f)) == 0 && wrote;
    wrote = fclose(f) == 0 && wrote;
  }
  if (!wrote || rename(stamp_part.c_str(), stamp.c_str()) != 0) {
    const std::string e = strerror(errno);
    unlink(stamp_part.c_str());
    r.why = "the import could not be written (rom.txt: " + e + ")";
    return r;
  }
  sync_fd_path(r.dir, O_RDONLY | O_DIRECTORY);
  r.ok = true;
  r.romfs = spec(rom, c.romfs_offset, c.romfs_size);
  return r;
}

}  // namespace import_cache
