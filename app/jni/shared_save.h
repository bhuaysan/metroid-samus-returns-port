// A game's saves live in a folder of the device's shared storage, Samus-Returns/saves (its
// savestates beside them, Samus-Returns/states, and its end logs, Samus-Returns/logs), which an
// uninstall keeps, so a build signed with another key finds them again after a fresh install.
// Main.java derives the path from Environment.getExternalStorageDirectory() (never from an extra)
// and has the storage access (MANAGE_EXTERNAL_STORAGE on API 30+) before it passes it.
//
// What the app's private directories have (private_dir.h) cannot hold here: shared storage is a
// FUSE file system whose files the media provider owns, with modes and uids of its own, and any
// app with "all files access" may write there - the cost of a folder the player can see, which
// the owner chose. What is still checked: the path has exactly the shape Main.java makes (under
// /storage/, ending in /Samus-Returns/saves, no "." or ".." part, no empty part), and the folder
// is a real directory, opened with O_NOFOLLOW (a symlink is refused, never followed).
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

inline constexpr const char kSharedSaveTail[] = "/Samus-Returns/saves";

// The shape Main.java makes: "/storage/<parts>/Samus-Returns/saves", each part a plain name.
inline bool shared_save_path_ok(const char* p) {
  if (p == nullptr) return false;
  const size_t n = strlen(p), tail = sizeof kSharedSaveTail - 1;
  if (strncmp(p, "/storage/", 9) != 0 || n <= 9 + tail) return false;
  if (strcmp(p + n - tail, kSharedSaveTail) != 0) return false;
  for (const char* s = p + 1; *s != '\0';) {  // each part between slashes
    const char* e = strchr(s, '/');
    const size_t len = e != nullptr ? size_t(e - s) : strlen(s);
    if (len == 0 || (len == 1 && s[0] == '.') || (len == 2 && s[0] == '.' && s[1] == '.'))
      return false;
    s += len + (e != nullptr ? 1 : 0);
    if (e != nullptr && *s == '\0') return false;  // a trailing slash
  }
  return true;
}

// The folder is made when missing (its parent must exist: Main.java makes it) and must then be
// a real directory. `why` (not null, at least 96 bytes) says a refusal.
// shared_save_dir_at checks the directory alone (the host tests run it in a scratch directory).
inline bool shared_save_dir_at(const char* path, char* why, size_t why_size) {
  why[0] = '\0';
  if (mkdir(path, 0770) != 0 && errno != EEXIST) {
    snprintf(why, why_size, "cannot make it: %s", strerror(errno));
    return false;
  }
  const int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ELOOP || errno == ENOTDIR) snprintf(why, why_size, "a symlink or not a directory");
    else snprintf(why, why_size, "cannot open it: %s", strerror(errno));
    return false;
  }
  struct stat st;
  const bool dir = fstat(fd, &st) == 0 && S_ISDIR(st.st_mode);
  close(fd);
  if (!dir) snprintf(why, why_size, "not a directory");
  return dir;
}

// Savestates: beside the saves, <...>/Samus-Returns/states, made from a path shared_save_path_ok
// took. false when `out` is too small or `save` is not such a path.
inline bool shared_states_path(const char* save, char* out, size_t out_size) {
  if (!shared_save_path_ok(save)) return false;
  const size_t n = strlen(save), tail = sizeof kSharedSaveTail - 1;
  return size_t(snprintf(out, out_size, "%.*s/Samus-Returns/states", int(n - tail), save)) <
         out_size;
}

// The logs of runs that did not end ok (end_log.h), beside the saves:
// <...>/Samus-Returns/logs, made from a path shared_save_path_ok took. false when `out` is too
// small or `save` is not such a path.
inline bool shared_logs_path(const char* save, char* out, size_t out_size) {
  if (!shared_save_path_ok(save)) return false;
  const size_t n = strlen(save), tail = sizeof kSharedSaveTail - 1;
  return size_t(snprintf(out, out_size, "%.*s/Samus-Returns/logs", int(n - tail), save)) <
         out_size;
}

inline bool shared_save_dir(const char* path, char* why, size_t why_size) {
  if (!shared_save_path_ok(path)) {
    snprintf(why, why_size, "not /storage/.../Samus-Returns/saves");
    return false;
  }
  return shared_save_dir_at(path, why, why_size);
}
