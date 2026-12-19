// A run that ends other than ok (a guest's STOP, a renderer's stop or failure, a guest that ended
// without a word or went quiet) leaves a log the player can pull: the end of the guest's log (at
// most kEndLogTail bytes) and the app's END line, in <logs>/<stamp>.txt. <logs> is the app's logs
// directory (private_dir.h). At most kEndLogsKept logs of this form are kept, the oldest removed;
// a file of any other name there is never touched.
//
// The directory is opened with O_NOFOLLOW (a symlinked logs folder is refused, never followed),
// the log is made with O_CREAT | O_EXCL | O_NOFOLLOW inside it (an existing name or a planted
// symlink is never written through), and every removal is an unlinkat in that same directory.
// A failure is returned with its reason; the caller logs it and the run's result stays as it is.
#pragma once

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

inline constexpr int kEndLogsKept = 10;
inline constexpr off_t kEndLogTail = 65536;

// A name end_log_write makes: "yyyymmdd-hhmmss.txt", or "yyyymmdd-hhmmss-N.txt" (N 1-9) for a
// second log in the same second.
inline bool end_log_name(const char* n) {
  for (int i = 0; i < 15; ++i)
    if (i == 8 ? n[i] != '-' : (n[i] < '0' || n[i] > '9')) return false;
  const char* rest = n + 15;
  if (rest[0] == '-' && rest[1] >= '1' && rest[1] <= '9') rest += 2;
  return strcmp(rest, ".txt") == 0;
}

// Older first: by the stamp, then the suffix ("" before "-1" before "-2"). Both end_log_name.
inline int end_log_order(const char* a, const char* b) {
  const int s = strncmp(a, b, 15);
  if (s != 0) return s;
  return (a[15] == '-' ? a[16] : '0') - (b[15] == '-' ? b[16] : '0');
}

namespace end_log_detail {
// Writes all of buf to fd; false on any error or short write.
inline bool put(int fd, const char* buf, size_t n) {
  while (n > 0) {
    const ssize_t w = write(fd, buf, n);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) return false;
    buf += w, n -= size_t(w);
  }
  return true;
}
}  // namespace end_log_detail

// Writes the log of a run that ended at `now` into `dir` (which the caller has checked or made,
// e.g. with private_dir) and removes the oldest logs beyond kEndLogsKept, never the one just
// written. `guest_log` may be missing (then the log says so). true with the log's path in `out`;
// false with the reason in `why` (at least 128 bytes) - a log made but not wholly written is
// removed again. A removal that fails is named in `why` with true returned.
// `label` heads `end_line` in the log ("--- <label> ---"): the app's END line, or a renderer's
// STOP line.
inline bool end_log_write(const char* dir, const char* guest_log, const char* end_line, time_t now,
                          char* out, size_t out_size, char* why, size_t why_size,
                          const char* label = "the app's END line") {
  why[0] = '\0';
  out[0] = '\0';
  const int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (dfd < 0) {
    snprintf(why, why_size, "%s: %s", dir,
             errno == ELOOP || errno == ENOTDIR ? "a symlink or not a directory" : strerror(errno));
    return false;
  }
  struct tm t;
  char stamp[32], name[40];
  if (localtime_r(&now, &t) == nullptr || strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &t) != 15) {
    close(dfd);
    snprintf(why, why_size, "the time cannot be written as a name");
    return false;
  }
  int fd = -1;
  for (int k = 0; k < 10 && fd < 0; ++k) {
    if (k == 0) snprintf(name, sizeof name, "%s.txt", stamp);
    else snprintf(name, sizeof name, "%s-%d.txt", stamp, k);
    fd = openat(dfd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0660);
    if (fd < 0 && errno != EEXIST) break;
  }
  if (fd < 0) {
    snprintf(why, why_size, "%s/%s: %s", dir, name, strerror(errno));
    close(dfd);
    return false;
  }
  // The guest's log: its own file in the app's private storage (guest.log, or the recording's
  // through that symlink), its last kEndLogTail bytes.
  static char buf[kEndLogTail];
  char head[200];
  bool ok = true;
  const int gfd = open(guest_log, O_RDONLY | O_CLOEXEC);
  struct stat st;
  if (gfd < 0 || fstat(gfd, &st) != 0) {
    snprintf(head, sizeof head, "(the guest's log %s cannot be read: %s)\n", guest_log, strerror(errno));
    ok = end_log_detail::put(fd, head, strlen(head));
  } else {
    const off_t at = st.st_size > kEndLogTail ? st.st_size - kEndLogTail : 0;
    if (at > 0) {
      snprintf(head, sizeof head, "(the first %lld bytes of the guest's log are left out)\n", (long long)at);
      ok = end_log_detail::put(fd, head, strlen(head));
    }
    const ssize_t n = ok ? pread(gfd, buf, sizeof buf, at) : 0;
    if (n < 0) ok = false;
    if (ok && n > 0) ok = end_log_detail::put(fd, buf, size_t(n)) &&
                          (buf[n - 1] == '\n' || end_log_detail::put(fd, "\n", 1));
  }
  if (gfd >= 0) close(gfd);
  snprintf(head, sizeof head, "--- %s ---\n", label);
  ok = ok && end_log_detail::put(fd, head, strlen(head)) &&
       end_log_detail::put(fd, end_line, strlen(end_line)) && end_log_detail::put(fd, "\n", 1);
  const int werr = errno;
  if (close(fd) != 0) ok = false;
  if (!ok) {
    unlinkat(dfd, name, 0);
    close(dfd);
    snprintf(why, why_size, "%s/%s: not written: %s", dir, name, strerror(werr));
    return false;
  }
  snprintf(out, out_size, "%s/%s", dir, name);
  // The oldest logs beyond kEndLogsKept, by name. Listed through a new descriptor of the same
  // directory: one opened before the log was made may not list it (btrfs fixes a directory's
  // listing when it is opened; seen in tests/app/t_private_dir.cpp on the host).
  const int lfd = openat(dfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  DIR* d = lfd >= 0 ? fdopendir(lfd) : nullptr;
  if (d == nullptr) {
    if (lfd >= 0) close(lfd);
    close(dfd);
    snprintf(why, why_size, "%s: not listed, nothing removed: %s", dir, strerror(errno));
    return true;
  }
  constexpr int kMax = 256;  // more of them than this: the oldest of the first kMax listed go
  static char names[kMax][32];
  int count = 0;
  for (struct dirent* e; (e = readdir(d)) != nullptr && count < kMax;)
    if (const size_t len = strlen(e->d_name); len < sizeof names[0] && end_log_name(e->d_name))
      memcpy(names[count++], e->d_name, len + 1);
  closedir(d);
  qsort(names, size_t(count), sizeof names[0],
        [](const void* a, const void* b) { return end_log_order((const char*)a, (const char*)b); });
  for (int i = 0, excess = count - kEndLogsKept; i < count && excess > 0; ++i) {
    if (strcmp(names[i], name) == 0) continue;  // a clock set back: the new one stays
    --excess;
    if (unlinkat(dfd, names[i], 0) != 0 && why[0] == '\0')
      snprintf(why, why_size, "%s/%s not removed: %s", dir, names[i], strerror(errno));
  }
  close(dfd);
  return true;
}
