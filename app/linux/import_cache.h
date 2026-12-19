// The player's dump on BananaOS: the first start from the menu imports it into a cache on the
// card, later starts reuse that. The checks are romcore's
// (romtool/src/romcore.h): a decrypted NCSD, named by the build hash in its ExeFS header.
//
// Unlike Android's import the RomFS is not copied: the guest reads it from the dump itself
// (--romfs <dump>:<offset>:<size>), so the cache holds only what the dump does not:
//   <root>/<build>/code.elf   romtool elf's image of the dump's .code (the guest's --image)
//   <root>/<build>/rom.txt    the stamp: the dump's size and mtime when it was imported and
//                             its RomFS range; written last (a .part file renamed), so a cache
//                             without it is an import that did not finish and is redone.
// <root>/<build> is also the run's --files directory (saves, shader caches, logs of the core).
// BananaOS's /data is exFAT: no symlinks or hard links are made, only files and renames.
#ifndef APP_LINUX_IMPORT_CACHE_H
#define APP_LINUX_IMPORT_CACHE_H

#include <stdint.h>

#include <string>

#include "romcore.h"

namespace import_cache {

struct Result {
  bool ok = false;
  bool reused = false;   // ok from the stamp, no check run
  std::string build;     // ExeFS header's .code hash (64 hex digits)
  std::string product;   // NCCH product code (docs/titles/msr.md section 9: CTR-P-A9AP)
  std::string dir;       // <root>/<build>
  std::string romfs;     // "<absolute dump path>:<offset>:<size>", both decimal (cli.h)
  std::string why;       // a refusal, one line in a player's words
};

// The build of `rom` by its headers alone (romcore::identify): milliseconds for any dump, for
// BananaOS's pick hook (it must answer within 3 s). ok with build and product, or why.
Result identify(const char* rom);

// The cache of `rom` under `root` (which must exist): reused when its stamp names the dump's
// current size and mtime and code.elf is there; otherwise imported anew (romcore::check over the
// whole dump, then code.elf, then the stamp). `progress` as romcore's. A dump that changes while
// it is imported is refused, and its stamp is not written.
Result prepare(const char* rom, const char* root, romcore::ProgressFn progress = nullptr,
               void* ctx = nullptr);

}  // namespace import_cache

#endif  // APP_LINUX_IMPORT_CACHE_H
