// A directory the app owns under its private storage is used only when it
// is a real directory of the app's own uid and closed to group and others. The app makes it 0700;
// one that exists with a wider mode (`run-as mkdir` makes 0777) is repaired to 0700; a symlink, a
// non-directory or a directory of another uid is refused. Otherwise another app that can reach the
// directory could plant a shader binary in the cache or a save.
// The directory is opened with O_NOFOLLOW (a symlink is refused, never followed) and checked and
// repaired through that descriptor (fstat, fchmod), so it cannot be swapped between check and use.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

enum class PrivateDir { kOk, kRepaired, kRefused };

// `why` (not null, at least 96 bytes) says the refusal, or the old mode of a repair.
inline PrivateDir private_dir(const char* path, char* why, size_t why_size) {
  why[0] = '\0';
  if (mkdir(path, 0700) != 0 && errno != EEXIST) {
    snprintf(why, why_size, "cannot make it: %s", strerror(errno));
    return PrivateDir::kRefused;
  }
  const int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ELOOP || errno == ENOTDIR) snprintf(why, why_size, "a symlink or not a directory");
    else snprintf(why, why_size, "cannot open it: %s", strerror(errno));
    return PrivateDir::kRefused;
  }
  struct stat st;
  PrivateDir r = PrivateDir::kOk;
  if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)) {
    snprintf(why, why_size, "not a directory");
    r = PrivateDir::kRefused;
  } else if (st.st_uid != geteuid()) {
    snprintf(why, why_size, "owned by uid %u, not ours", unsigned(st.st_uid));
    r = PrivateDir::kRefused;
  } else if ((st.st_mode & 077) != 0) {
    if (fchmod(fd, 0700) != 0) {
      snprintf(why, why_size, "cannot repair mode %o: %s", unsigned(st.st_mode & 07777),
               strerror(errno));
      r = PrivateDir::kRefused;
    } else {
      snprintf(why, why_size, "was mode %o", unsigned(st.st_mode & 07777));
      r = PrivateDir::kRepaired;
    }
  }
  close(fd);
  return r;
}
