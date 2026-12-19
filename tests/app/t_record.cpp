// The recording's file work (app/jni/record.h) on the host, in a scratch directory:
// t_record <dir>. Prints "PASS record" last, or "FAIL ..." lines and exits 1.
//   name     record_name gives YYYYMMDD-HHMMSS; record_is_name takes that form and "-2".."-9" after
//            it, nothing else
//   copy     record_copy_tree copies regular files (0600) and directories (0700) to any depth up
//            to 16, byte for byte; a symlink in the tree is left out, its target neither copied nor
//            touched; a missing source is an empty copy
//   remove   record_remove_at deletes a tree, and a symlink in it as a link: the directory it
//            points to and its file stay
//   prune    record_prune keeps the newest `keep` by name, deletes the rest whole, leaves entries
//            of other names alone; with no more than `keep` it deletes nothing
#include "record.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace {

int g_fail = 0;
#define CHECK(c)                                          \
  do {                                                    \
    if (!(c)) {                                           \
      printf("FAIL line %d: %s\n", __LINE__, #c);         \
      g_fail = 1;                                         \
    }                                                     \
  } while (0)

void put(const char* path, const char* text) {
  FILE* f = fopen(path, "w");
  if (f != nullptr) {
    fputs(text, f);
    fclose(f);
  }
}
bool same(const char* path, const char* text) {
  char buf[256] = "";
  FILE* f = fopen(path, "r");
  if (f == nullptr) return false;
  const size_t n = fread(buf, 1, sizeof buf - 1, f);
  fclose(f);
  buf[n] = 0;
  return strcmp(buf, text) == 0;
}
bool exists(const char* path) {
  struct stat st;
  return lstat(path, &st) == 0;
}
mode_t mode(const char* path) {
  struct stat st;
  return lstat(path, &st) == 0 ? st.st_mode : 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: t_record <dir>\n");
    return 2;
  }
  char root[1024], p[1200], q[2048];
  snprintf(root, sizeof root, "%s/t_record", argv[1]);
  {
    const int fd = open(argv[1], O_RDONLY | O_DIRECTORY);
    if (fd >= 0) {
      record_remove_at(fd, "t_record");
      close(fd);
    }
  }
  CHECK(mkdir(root, 0700) == 0);

  // name
  char name[24];
  struct tm tm = {};
  tm.tm_year = 126, tm.tm_mon = 10, tm.tm_mday = 30, tm.tm_hour = 9, tm.tm_min = 5, tm.tm_sec = 7;
  tm.tm_isdst = -1;
  record_name(mktime(&tm), name, sizeof name);
  CHECK(strcmp(name, "20261130-090507") == 0);
  CHECK(record_is_name("20261130-090507") && record_is_name("20261130-090507-2") &&
        record_is_name("20261130-090507-9"));
  CHECK(!record_is_name("20261130-090507-1") && !record_is_name("20261130-090507-10") &&
        !record_is_name("20261130_090507") && !record_is_name("2026113a-090507") &&
        !record_is_name("20261130-09050") && !record_is_name("20261130-090507-x") &&
        !record_is_name("notes") && !record_is_name(""));

  // copy
  snprintf(p, sizeof p, "%s/src", root);
  mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/src/savedata", root);
  mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/src/savedata/save00.bin", root);
  put(p, "hello");
  chmod(p, 0644);
  snprintf(p, sizeof p, "%s/src/a", root);
  mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/src/a/b", root);
  mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/src/a/b/deep.bin", root);
  put(p, "deep");
  snprintf(p, sizeof p, "%s/outside", root);
  mkdir(p, 0700);
  snprintf(p, sizeof p, "%s/outside/secret", root);
  put(p, "not ours to copy");
  snprintf(p, sizeof p, "%s/outside", root);
  snprintf(q, sizeof q, "%s/src/link", root);
  CHECK(symlink(p, q) == 0);
  snprintf(p, sizeof p, "%s/src", root);
  snprintf(q, sizeof q, "%s/dst", root);
  uint32_t files = 0;
  uint64_t bytes = 0;
  CHECK(record_copy_tree(p, q, &files, &bytes));
  CHECK(files == 2 && bytes == 9);
  snprintf(q, sizeof q, "%s/dst/savedata/save00.bin", root);
  CHECK(same(q, "hello") && (mode(q) & 0777) == 0600);
  snprintf(q, sizeof q, "%s/dst/a/b/deep.bin", root);
  CHECK(same(q, "deep"));
  snprintf(q, sizeof q, "%s/dst/a", root);
  CHECK((mode(q) & 0777) == 0700 && S_ISDIR(mode(q)));
  snprintf(q, sizeof q, "%s/dst/link", root);
  CHECK(!exists(q));
  snprintf(p, sizeof p, "%s/nothing", root);
  snprintf(q, sizeof q, "%s/empty", root);
  files = 0, bytes = 0;
  CHECK(record_copy_tree(p, q, &files, &bytes) && files == 0 && S_ISDIR(mode(q)));

  // remove
  {
    const int fd = open(root, O_RDONLY | O_DIRECTORY);
    CHECK(record_remove_at(fd, "src"));
    close(fd);
  }
  snprintf(p, sizeof p, "%s/src", root);
  CHECK(!exists(p));
  snprintf(p, sizeof p, "%s/outside/secret", root);
  CHECK(same(p, "not ours to copy"));

  // prune
  snprintf(p, sizeof p, "%s/rec", root);
  mkdir(p, 0700);
  const char* names[] = {"20261130-090507", "20261129-235959", "20261130-090507-2",
                         "20250101-000000", "20261201-000000"};
  for (const char* n : names) {
    snprintf(q, sizeof q, "%s/%s", p, n);
    mkdir(q, 0700);
    snprintf(q, sizeof q, "%s/%s/save", p, n);
    mkdir(q, 0700);
    snprintf(q, sizeof q, "%s/%s/save/x", p, n);
    put(q, "x");
  }
  snprintf(q, sizeof q, "%s/notes", p);
  put(q, "keep me");
  snprintf(q, sizeof q, "%s/2026", p);
  mkdir(q, 0700);
  int deleted = -1;
  CHECK(record_prune(p, 5, &deleted) && deleted == 0);
  CHECK(record_prune(p, 3, &deleted) && deleted == 2);
  for (const char* n : names) {
    snprintf(q, sizeof q, "%s/%s", p, n);
    const bool old = strcmp(n, "20250101-000000") == 0 || strcmp(n, "20261129-235959") == 0;
    if (exists(q) == old) printf("FAIL prune: %s %s\n", n, old ? "kept" : "deleted"), g_fail = 1;
  }
  snprintf(q, sizeof q, "%s/notes", p);
  CHECK(same(q, "keep me"));
  snprintf(q, sizeof q, "%s/2026", p);
  CHECK(exists(q));
  CHECK(record_prune(p, 1, &deleted) && deleted == 2);
  snprintf(q, sizeof q, "%s/20261201-000000", p);
  CHECK(exists(q));

  if (g_fail) return 1;
  printf("PASS record\n");
  return 0;
}
