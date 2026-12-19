// Host test of app/jni/private_dir.h: the app's own directories are 0700 and its own; a wider mode
// is repaired, a symlink / file / foreign uid / missing parent refused.
// app/jni/end_log.h: the end log's name, content, the ten kept, a planted symlink never written
// through, a symlinked logs folder refused.
// Usage: t_private_dir <scratch dir>      Last line "PASS private_dir".
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "private_dir.h"
#include "end_log.h"

static int failures = 0;
static void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL %s\n", what);
  ++failures;
}
static void put_text(const char* path, const char* text) {
  FILE* f = fopen(path, "w");
  if (f != nullptr) fputs(text, f), fclose(f);
}
static unsigned mode_of(const char* p) {
  struct stat st;
  return lstat(p, &st) == 0 ? unsigned(st.st_mode & 07777) : 99999u;
}

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  char base[1024], p[1200], q[1200], why[128];
  snprintf(base, sizeof base, "%s/private_dir", argv[1]);
  snprintf(p, sizeof p, "rm -rf '%s'", base);
  if (system(p) != 0) return 2;
  mkdir(argv[1], 0700);
  mkdir(base, 0700);
  umask(0);  // a 0700 result must come from the code, not from the umask

  snprintf(p, sizeof p, "%s/new", base);
  check(private_dir(p, why, sizeof why) == PrivateDir::kOk, "a new directory is not ok");
  check(mode_of(p) == 0700, "a new directory is not 0700");
  check(private_dir(p, why, sizeof why) == PrivateDir::kOk, "an existing 0700 directory is not ok");

  const unsigned wide[] = {0777, 0755, 0750, 0705, 0770, 0701};
  for (unsigned m : wide) {
    snprintf(p, sizeof p, "%s/wide%o", base, m);
    mkdir(p, m);
    chmod(p, m);
    const PrivateDir r = private_dir(p, why, sizeof why);
    char what[200];
    snprintf(what, sizeof what, "mode %o is not repaired (result %d)", m, int(r));
    check(r == PrivateDir::kRepaired, what);
    snprintf(what, sizeof what, "mode %o is not 0700 afterwards (%o)", m, mode_of(p));
    check(mode_of(p) == 0700, what);
    char want[32];
    snprintf(want, sizeof want, "was mode %o", m);
    snprintf(what, sizeof what, "the repair does not name the old mode %o: \"%s\"", m, why);
    check(strstr(why, want) != nullptr, what);
  }

  // A symlink to a directory is refused, not followed (and the target is untouched).
  snprintf(p, sizeof p, "%s/target", base);
  mkdir(p, 0755);
  chmod(p, 0755);
  snprintf(q, sizeof q, "%s/link", base);
  check(symlink(p, q) == 0, "cannot make the symlink");
  check(private_dir(q, why, sizeof why) == PrivateDir::kRefused, "a symlink is not refused");
  check(strstr(why, "symlink") != nullptr, "the symlink refusal does not say symlink");
  check(mode_of(p) == 0755, "the symlink's target was changed");
  snprintf(q, sizeof q, "%s/dangling", base);
  check(symlink("/nonexistent-r128", q) == 0, "cannot make the dangling symlink");
  check(private_dir(q, why, sizeof why) == PrivateDir::kRefused, "a dangling symlink is not refused");

  snprintf(q, sizeof q, "%s/file", base);
  const int fd = open(q, O_CREAT | O_WRONLY, 0600);
  if (fd >= 0) close(fd);
  check(fd >= 0 && private_dir(q, why, sizeof why) == PrivateDir::kRefused, "a file is not refused");

  // A directory of another uid is refused.
  if (geteuid() == 0) {
    snprintf(q, sizeof q, "%s/foreign", base);
    mkdir(q, 0700);
    check(chown(q, 12345, 12345) == 0, "chown failed");
    check(private_dir(q, why, sizeof why) == PrivateDir::kRefused, "a foreign uid is not refused");
  } else {
    // A real directory of another uid ("/" belongs to the current user in some sandboxes).
    const char* candidates[] = {"/", "/etc", "/usr", "/proc", "/sys"};
    const char* foreign = nullptr;
    for (const char* candidate : candidates) {
      struct stat st;
      if (stat(candidate, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid != geteuid()) {
        foreign = candidate;
        break;
      }
    }
    check(foreign != nullptr, "no directory of another uid found");
    if (foreign != nullptr) {
      const unsigned before = mode_of(foreign);
      check(private_dir(foreign, why, sizeof why) == PrivateDir::kRefused,
            "a foreign directory is not refused");
      check(strstr(why, "uid") != nullptr, "the foreign refusal does not name the uid");
      check(mode_of(foreign) == before, "a foreign directory's mode was changed");
    }
  }
  snprintf(q, sizeof q, "%s/no/such/dir", base);
  check(private_dir(q, why, sizeof why) == PrivateDir::kRefused, "a missing parent is not refused");

  const char* log_names[] = {"20261209-120000.txt", "20261209-120000-1.txt", "20261209-120000-9.txt"};
  for (const char* n : log_names) check(end_log_name(n), "an end log's name is not taken as one");
  const char* other_names[] = {"", "20261209-120000.tx", "20261209-120000-0.txt", "20261209-120000-10.txt",
                               "2026120a-120000.txt", "20261209_120000.txt", "20261209-120000.txt.bak",
                               "notes.txt", "20261209-12000.txt", ".20261209-120000.txt"};
  for (const char* n : other_names)
    if (end_log_name(n)) printf("FAIL taken as an end log's name: \"%s\"\n", n), ++failures;
  check(end_log_order("20261209-120000.txt", "20261209-120000-1.txt") < 0 &&
            end_log_order("20261209-120000-2.txt", "20261209-120001.txt") < 0 &&
            end_log_order("20261209-120000-2.txt", "20261209-120000-1.txt") > 0,
        "end logs are not ordered by stamp, then suffix");
  {
    char logs[1200], glog[1200], out[1300], ewhy[300], body[200000];
    snprintf(logs, sizeof logs, "%s/logs", base);
    mkdir(logs, 0700);
    snprintf(glog, sizeof glog, "%s/guest.log", base);
    // A guest log of 70000 bytes ending in a STOP line: the log holds its last 65536 bytes.
    FILE* g = fopen(glog, "w");
    for (int i = 0; g != nullptr && i < 7000; ++i) fprintf(g, "line %04d\n", i % 10000);
    if (g != nullptr) fprintf(g, "guest: STOP forced at frame 3 (test)\n"), fclose(g);
    struct tm tm0 = {};
    tm0.tm_year = 2026 - 1900, tm0.tm_mon = 11, tm0.tm_mday = 9, tm0.tm_hour = 12, tm0.tm_isdst = -1;
    const time_t t0 = mktime(&tm0);
    auto slurp = [&](const char* path) -> size_t {
      body[0] = '\0';
      FILE* f = fopen(path, "r");
      if (f == nullptr) return 0;
      const size_t n = fread(body, 1, sizeof body - 1, f);
      fclose(f);
      body[n] = '\0';
      return n;
    };
    char want[1400];
    snprintf(want, sizeof want, "%s/20261209-120000.txt", logs);
    check(end_log_write(logs, glog, "END FAIL: the line", t0, out, sizeof out, ewhy, sizeof ewhy) &&
              strcmp(out, want) == 0 && ewhy[0] == '\0',
          "the end log is not written as <logs>/20261209-120000.txt");
    const size_t n = slurp(want);
    const char* tail = "guest: STOP forced at frame 3 (test)\n--- the app's END line ---\nEND FAIL: the line\n";
    const char* hdr = "(the first 4501 bytes of the guest's log are left out)\n";
    check(strncmp(body, hdr, strlen(hdr)) == 0 &&
              n == strlen(hdr) + 65536 + strlen("--- the app's END line ---\nEND FAIL: the line\n") &&
              n >= strlen(tail) && strcmp(body + n - strlen(tail), tail) == 0,
          "the end log is not the guest log's last 64 KiB and the END line");
    // The same second again: -1; a symlink planted at the next name is not written through.
    char planted[1300], target[1300];
    snprintf(target, sizeof target, "%s/target.txt", base);
    put_text(target, "untouched\n");
    snprintf(planted, sizeof planted, "%s/20261209-120000-1.txt", logs);
    check(symlink(target, planted) == 0, "cannot plant the symlink");
    snprintf(want, sizeof want, "%s/20261209-120000-2.txt", logs);
    check(end_log_write(logs, "/no/such/guest.log", "END FAIL: two", t0, out, sizeof out, ewhy, sizeof ewhy) &&
              strcmp(out, want) == 0,
          "a second log in the same second is not -2 past a planted symlink");
    slurp(target);
    check(strcmp(body, "untouched\n") == 0, "a planted symlink was written through");
    slurp(want);
    check(strncmp(body, "(the guest's log /no/such/guest.log cannot be read: ", 52) == 0 &&
              strstr(body, "END FAIL: two\n") != nullptr,
          "a missing guest log is not named in the end log");
    unlink(planted);
    // Twelve older logs and a file of another name: after a write the ten newest of ours stay.
    for (int i = 0; i < 12; ++i) {
      snprintf(want, sizeof want, "%s/2026110%d-0000%02d.txt", logs, i / 6 + 1, i);
      put_text(want, "old\n");
    }
    snprintf(want, sizeof want, "%s/notes.txt", logs);
    put_text(want, "the player's\n");
    check(end_log_write(logs, glog, "END FAIL: three", t0 + 1, out, sizeof out, ewhy, sizeof ewhy) &&
              ewhy[0] == '\0',
          "the third end log was not written");
    int ours = 0, oldest_left = 0;
    for (int i = 0; i < 12; ++i) {
      snprintf(want, sizeof want, "%s/2026110%d-0000%02d.txt", logs, i / 6 + 1, i);
      if (access(want, F_OK) == 0) ++ours, oldest_left = oldest_left == 0 ? i + 1 : oldest_left;
    }
    snprintf(want, sizeof want, "%s/20261209-120000.txt", logs);
    const bool first_left = access(want, F_OK) == 0;
    snprintf(want, sizeof want, "%s/20261209-120000-2.txt", logs);
    const bool second_left = access(want, F_OK) == 0;
    snprintf(want, sizeof want, "%s/notes.txt", logs);
    check(ours == 7 && oldest_left == 6 && first_left && second_left && access(out, F_OK) == 0 &&
              access(want, F_OK) == 0,
          "not the ten newest end logs kept (and the player's file)");
    // A clock set back: the new log is the oldest by name and still stays; ten are kept.
    check(end_log_write(logs, glog, "END FAIL: back", t0 - 86400 * 400, out, sizeof out, ewhy, sizeof ewhy) &&
              access(out, F_OK) == 0,
          "a log written with a clock set back was removed at once");
    snprintf(want, sizeof want, "%s/20261101-000005.txt", logs);
    check(access(want, F_OK) != 0, "the oldest log was not removed for the one written with a clock set back");
    // A symlinked logs folder is refused, its target untouched; so is a missing one.
    char link[1300], tdir[1300];
    snprintf(tdir, sizeof tdir, "%s/elsewhere", base);
    mkdir(tdir, 0700);
    snprintf(link, sizeof link, "%s/logs-link", base);
    check(symlink(tdir, link) == 0, "cannot make the logs symlink");
    check(!end_log_write(link, glog, "END FAIL", t0, out, sizeof out, ewhy, sizeof ewhy) &&
              strstr(ewhy, "symlink") != nullptr,
          "a symlinked logs folder is not refused as a symlink");
    snprintf(want, sizeof want, "%s/20261209-120000.txt", tdir);
    check(access(want, F_OK) != 0, "a log was written through the symlinked folder");
    snprintf(want, sizeof want, "%s/no-such", base);
    check(!end_log_write(want, glog, "END FAIL", t0, out, sizeof out, ewhy, sizeof ewhy) && ewhy[0] != '\0',
          "a missing logs folder is not refused by name");
  }

  // end_log.h: a write that fails is reported as failed and leaves nothing;
  // a guest log without a last newline is ended before the END line; a 1 MiB guest log is cut to
  // its last 64 KiB; a directory with a log's name is never removed by the pruning.
  {
    char logs[1200], glog[1200], out[1300], ewhy[300];
    static char body[300000];
    auto slurp = [&](const char* path) -> size_t {
      body[0] = '\0';
      FILE* f = fopen(path, "r");
      if (f == nullptr) return 0;
      const size_t n = fread(body, 1, sizeof body - 1, f);
      fclose(f);
      body[n] = '\0';
      return n;
    };
    auto entries = [](const char* dir) {
      int n = 0;
      if (DIR* d = opendir(dir)) {
        while (struct dirent* e = readdir(d))
          if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) ++n;
        closedir(d);
      }
      return n;
    };
    struct tm tm0 = {};
    tm0.tm_year = 2026 - 1900, tm0.tm_mon = 11, tm0.tm_mday = 10, tm0.tm_hour = 12, tm0.tm_isdst = -1;
    const time_t t0 = mktime(&tm0);
    snprintf(glog, sizeof glog, "%s/guest-1m.log", base);
    FILE* g = fopen(glog, "w");
    for (int i = 0; g != nullptr && i < 1048576 / 16; ++i) fprintf(g, "guest line %04d\n", i % 10000);
    if (g != nullptr) fprintf(g, "guest: STOP last\n"), fclose(g);
    const long gsize = 1048576 + 17;

    // A write that fails part-way (a file size limit, as a full disk would): false, why names it,
    // and the half-written log is removed again.
    snprintf(logs, sizeof logs, "%s/logs-full", base);
    mkdir(logs, 0700);
    struct rlimit old_lim;
    getrlimit(RLIMIT_FSIZE, &old_lim);
    signal(SIGXFSZ, SIG_IGN);
    struct rlimit lim = old_lim;
    lim.rlim_cur = 4096;
    setrlimit(RLIMIT_FSIZE, &lim);
    const bool wrote = end_log_write(logs, glog, "END FAIL: full", t0, out, sizeof out, ewhy, sizeof ewhy);
    setrlimit(RLIMIT_FSIZE, &old_lim);
    signal(SIGXFSZ, SIG_DFL);
    check(!wrote && strstr(ewhy, "not written") != nullptr, "a log that could not be wholly written is reported as written");
    check(entries(logs) == 0, "a log not wholly written was left in the logs folder");

    // A 1 MiB guest log: only its last 65536 bytes, with the bytes left out named.
    snprintf(logs, sizeof logs, "%s/logs-big", base);
    mkdir(logs, 0700);
    check(end_log_write(logs, glog, "END FAIL: big", t0, out, sizeof out, ewhy, sizeof ewhy),
          "the end log of a 1 MiB guest log was not written");
    const size_t n = slurp(out);
    char hdr[200];
    snprintf(hdr, sizeof hdr, "(the first %ld bytes of the guest's log are left out)\n", gsize - 65536);
    const char* tail = "guest: STOP last\n--- the app's END line ---\nEND FAIL: big\n";
    check(strncmp(body, hdr, strlen(hdr)) == 0 && n == strlen(hdr) + 65536 + strlen("--- the app's END line ---\nEND FAIL: big\n") &&
              strcmp(body + n - strlen(tail), tail) == 0,
          "the end log of a 1 MiB guest log is not its last 64 KiB and the END line");

    // A guest log whose last line has no newline (a guest killed mid-line): the END line starts
    // on a line of its own.
    snprintf(glog, sizeof glog, "%s/guest-cut.log", base);
    put_text(glog, "guest: first\nguest: cut mid-li");
    snprintf(logs, sizeof logs, "%s/logs-cut", base);
    mkdir(logs, 0700);
    check(end_log_write(logs, glog, "END FAIL: cut", t0, out, sizeof out, ewhy, sizeof ewhy),
          "the end log of a cut guest log was not written");
    slurp(out);
    check(strcmp(body, "guest: first\nguest: cut mid-li\n--- the app's END line ---\nEND FAIL: cut\n") == 0,
          "a guest log without its last newline runs into the END line");

    // A directory with a log's name, the oldest by name: the pruning never removes it.
    snprintf(logs, sizeof logs, "%s/logs-dir", base);
    mkdir(logs, 0700);
    char nm[1400];
    snprintf(nm, sizeof nm, "%s/20000101-000000.txt", logs);
    mkdir(nm, 0700);
    for (int i = 0; i < 12; ++i) {
      snprintf(nm, sizeof nm, "%s/20261101-0000%02d.txt", logs, i);
      put_text(nm, "old\n");
    }
    check(end_log_write(logs, glog, "END FAIL: dir", t0, out, sizeof out, ewhy, sizeof ewhy),
          "the end log beside a directory with a log's name was not written");
    snprintf(nm, sizeof nm, "%s/20000101-000000.txt", logs);
    struct stat ds;
    check(lstat(nm, &ds) == 0 && S_ISDIR(ds.st_mode), "the pruning removed a directory with a log's name");
  }

  if (failures == 0) printf("PASS private_dir\n");
  return failures == 0 ? 0 : 1;
}
