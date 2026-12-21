// msr-import: the BananaOS launcher's helper, import_cache.h from the command line.
//   msr-import id ROM            the build by the headers alone (the pick hook, < 3 s):
//                                    "<build> <product code>" on stdout, exit 0
//   msr-import prepare ROM ROOT  the import cache <ROOT>/<build> made or reused: on stdout
//                                    "dir=<ROOT>/<build>" and "romfs=<dump>:<offset>:<size>",
//                                    exit 0; progress lines on stderr
// A refused dump: one line "msr: <dump>: <why>" on stderr, exit 1. Bad usage: exit 2.
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "import_cache.h"

namespace {

int64_t now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

// Every tenth of the dump hashed, one line.
bool on_progress(void* ctx, uint64_t done, uint64_t total) {
  int* last = static_cast<int*>(ctx);
  const int tenth = total > 0 ? int(done * 10 / total) : 0;
  if (tenth > *last) {
    *last = tenth;
    fprintf(stderr, "import: %d %% of %llu MB checked\n", tenth * 10,
            (unsigned long long)(total >> 20));
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && strcmp(argv[1], "id") == 0) {
    const import_cache::Result r = import_cache::identify(argv[2]);
    if (!r.ok) {
      fprintf(stderr, "msr: %s: %s\n", argv[2], r.why.c_str());
      return 1;
    }
    printf("%s %s\n", r.build.c_str(), r.product.c_str());
    return 0;
  }
  if (argc == 4 && strcmp(argv[1], "prepare") == 0) {
    const int64_t t0 = now_ms();
    int last = 0;
    const import_cache::Result r = import_cache::prepare(argv[2], argv[3], on_progress, &last);
    if (!r.ok) {
      fprintf(stderr, "msr: %s: %s\n", argv[2], r.why.c_str());
      return 1;
    }
    fprintf(stderr, "import: %s %s build %s in %lld ms\n", r.reused ? "reused" : "imported",
            r.product.c_str(), r.build.c_str(), (long long)(now_ms() - t0));
    printf("dir=%s\nromfs=%s\n", r.dir.c_str(), r.romfs.c_str());
    return 0;
  }
  fprintf(stderr,
          "usage: msr-import id ROM\n"
          "       msr-import prepare ROM ROOT\n");
  return 2;
}
