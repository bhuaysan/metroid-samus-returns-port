// The recording of an owner's play. A run without an input script is recorded into
// <files>/recordings/<name>/, <name> the run's start time (local, YYYYMMDD-HHMMSS, "-2" ... "-9"
// added when a run in the same second has the name already):
//   save/       a copy of the save directory as it was before the guest started (the replay's
//               --save-dir; the guest changes the original while it plays)
//   play.input  the guest's --record-input: the input HID took, per VBlank pair, with the marks
//               (L3) as comments
//   guest.log   the guest's log of the run; <files>/guest.log is then a symlink to it, so the
//               tools that read guest.log find this run's
// One recording per app start; the newest kRecordKeep are kept, older ones are deleted when a new
// one begins (only names of the recording form are touched). Every directory is the app's own
// and 0700 (private_dir.h), every file 0600. The save of the run's start and its log live
// together with the recording, so all three are copied and removed together.
#pragma once

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "private_dir.h"

constexpr int kRecordKeep = 5;

// "YYYYMMDD-HHMMSS" of `t` in local time; out holds at least 16 bytes.
inline void record_name(time_t t, char* out, size_t size) {
  struct tm tm;
  localtime_r(&t, &tm);
  strftime(out, size, "%Y%m%d-%H%M%S", &tm);
}

// A name of the recording form: 8 digits, '-', 6 digits, optionally '-' and one digit 2-9.
inline bool record_is_name(const char* s) {
  const size_t n = strlen(s);
  if (n != 15 && n != 17) return false;
  for (size_t i = 0; i < 15; ++i)
    if (i == 8 ? s[i] != '-' : (s[i] < '0' || s[i] > '9')) return false;
  return n == 15 || (s[15] == '-' && s[16] >= '2' && s[16] <= '9');
}

// Deletes `name` in the directory `at` and everything under it, never through a symlink (a
// symlink is removed itself). True when it is gone.
inline bool record_remove_at(int at, const char* name, int depth = 0) {
  struct stat st;
  if (fstatat(at, name, &st, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT;
  if (!S_ISDIR(st.st_mode)) return unlinkat(at, name, 0) == 0;
  if (depth > 16) return false;
  const int fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  DIR* d = fdopendir(fd);
  if (d == nullptr) {
    close(fd);
    return false;
  }
  bool ok = true;
  while (struct dirent* e = readdir(d)) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    ok = record_remove_at(dirfd(d), e->d_name, depth + 1) && ok;
  }
  closedir(d);
  return unlinkat(at, name, AT_REMOVEDIR) == 0 && ok;
}

// Copies the directory `from` into the new directory `to` (0700), its regular files (0600) and
// directories, depth at most 16; symlinks and anything else are left out, never followed.
// *files and *bytes count what was copied. False when a copy failed.
inline bool record_copy_tree(const char* from, const char* to, uint32_t* files, uint64_t* bytes,
                             int depth = 0) {
  if (depth > 16 || (mkdir(to, 0700) != 0 && errno != EEXIST)) return false;
  const int fd = open(from, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return errno == ENOENT;   // no save yet: an empty copy
  DIR* d = fdopendir(fd);
  if (d == nullptr) {
    close(fd);
    return false;
  }
  bool ok = true;
  char a[2048], b[2048];
  static char buf[1 << 16];
  while (struct dirent* e = readdir(d)) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    struct stat st;
    if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
      ok = false;
      continue;
    }
    snprintf(a, sizeof a, "%s/%s", from, e->d_name);
    snprintf(b, sizeof b, "%s/%s", to, e->d_name);
    if (S_ISDIR(st.st_mode)) {
      ok = record_copy_tree(a, b, files, bytes, depth + 1) && ok;
    } else if (S_ISREG(st.st_mode)) {
      const int in = openat(dirfd(d), e->d_name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
      const int out = open(b, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
      bool copied = in >= 0 && out >= 0;
      for (ssize_t n; copied && (n = read(in, buf, sizeof buf)) != 0;) {
        if (n < 0 || write(out, buf, size_t(n)) != n) copied = false;
        else *bytes += uint64_t(n);
      }
      if (in >= 0) close(in);
      if (out >= 0 && close(out) != 0) copied = false;
      if (copied) ++*files;
      ok = copied && ok;
    }
  }
  closedir(d);
  return ok;
}

// Deletes the oldest recordings in `dir` until at most `keep` are left; *deleted counts them.
// False when one could not be deleted, or the directory holds more than 256 recordings (more
// than the app ever leaves: then nothing is deleted).
inline bool record_prune(const char* dir, int keep, int* deleted) {
  *deleted = 0;
  const int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  DIR* d = fdopendir(fd);
  if (d == nullptr) {
    close(fd);
    return false;
  }
  static char names[256][18];
  int n = 0;
  bool ok = true;
  while (struct dirent* e = readdir(d)) {
    if (!record_is_name(e->d_name)) continue;
    if (n == 256) ok = false;
    else memcpy(names[n++], e->d_name, strlen(e->d_name) + 1);   // at most 17 + 1
  }
  if (ok && n > keep) {
    // The names sort as their times: the oldest first.
    qsort(names, size_t(n), sizeof names[0], [](const void* x, const void* y) {
      return strcmp(static_cast<const char*>(x), static_cast<const char*>(y));
    });
    for (int i = 0; ok && i < n - keep; ++i) {
      ok = record_remove_at(dirfd(d), names[i]);
      if (ok) ++*deleted;
    }
  }
  closedir(d);
  return ok;
}
