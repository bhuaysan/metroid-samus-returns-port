// Host test of boundary::create() when two creates race on one path: "two creates at once never
// both pass: the old file's lock is held until the rename, and a create that locked a file no
// longer at `path` fails". The interleavings are forced: this file wraps flock(2) and rename(2)
// as create() calls them (macros before boundary.h), so a second create runs at an exact point
// of the first. flock(2) locks belong to the open file description, so two creates in one
// process conflict as in two processes (docs/reference/flock(2) - Linux man-pages 6.13.txt).
//   (a) the second create runs between the first's open and its flock: the first then locks the
//       old file, no longer at `path`, and must fail; the second's file stays in place.
//   (b) the second create runs at the first's rename: the first still holds the old file's lock,
//       so the second fails by the lock and the first's rename puts its file in place.
//   (c) a <path>.new that a killed create left, full of old bytes: the next create starts from a
//       zeroed file and leaves no .new.
//   (d) 4 processes create the path at once, 200 times: exactly one passes each time.
// t_create_race <scratch dir>. Prints "PASS create_race" last, or "FAIL create_race: ..." and
// exits 1.
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
void (*g_before_flock)() = nullptr;   // run once, at the next flock(2) of create()
void (*g_before_rename)() = nullptr;  // run once, at the next rename(2) of create()
int race_flock(int fd, int op) {
  void (*hook)() = g_before_flock;
  g_before_flock = nullptr;
  if (hook != nullptr) hook();
  return (flock)(fd, op);
}
int race_rename(const char* from, const char* to) {
  void (*hook)() = g_before_rename;
  g_before_rename = nullptr;
  if (hook != nullptr) hook();
  return (rename)(from, to);
}
}  // namespace
#define flock(fd, op) race_flock(fd, op)
#define rename(from, to) race_rename(from, to)
#include "boundary.h"
#undef flock
#undef rename

namespace {

int failures = 0;
char g_path[1024];
boundary::Map g_inner;  // the create a hook runs
bool g_inner_ok = false;
const char* g_inner_why = "";

void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL create_race: %s\n", what);
  ++failures;
}

void release(boundary::Map& m) {
  if (m.base != nullptr) munmap(m.base, boundary::kFileBytes);
  if (m.fd >= 0) close(m.fd);
  m = boundary::Map();
}

void inner_create() { g_inner_ok = boundary::create(g_path, 100, &g_inner, &g_inner_why); }

bool same_file(int fd, const char* path) {
  struct stat a, b;
  return fstat(fd, &a) == 0 && stat(path, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool no_new_left() {
  char part[1100];
  snprintf(part, sizeof part, "%s.new", g_path);
  struct stat st;
  return stat(part, &st) != 0;
}

// An app that ran and died: the file at the path, its lock gone.
void outlived_run() {
  boundary::Map app;
  const char* why = "";
  check(boundary::create(g_path, 100, &app, &why), "the earlier app's create failed");
  release(app);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: t_create_race <scratch dir>\n");
    return 2;
  }
  snprintf(g_path, sizeof g_path, "%s/t_create_race.bin", argv[1]);
  unlink(g_path);
  const char* why = "";

  // (a) the second create between the first's open and its flock.
  outlived_run();
  g_before_flock = inner_create;
  boundary::Map first;
  why = "";
  const bool first_ok = boundary::create(g_path, 100, &first, &why);
  check(g_inner_ok, "(a) the second create, run between the first's open and flock, failed");
  check(!first_ok, "(a) both creates passed: the first locked a file no longer at the path");
  check(g_inner.fd >= 0 && same_file(g_inner.fd, g_path), "(a) the second create's file is not at the path");
  check(no_new_left(), "(a) a .new file is left");
  if (g_inner_ok && g_inner.control != nullptr) {
    boundary::Map guest;
    const char* gwhy = "";
    check(boundary::attach(g_path, &guest, &gwhy), "(a) a guest cannot attach the second create's file");
    if (guest.control != nullptr) {
      boundary::store(g_inner.control->frame_done, 5u);
      check(boundary::load(guest.control->frame_done) == 5u && !boundary::app_gone(guest),
            "(a) a guest does not map the passing create's file, its app alive");
    }
    release(guest);
  }
  release(first);
  release(g_inner);
  g_inner_ok = false;

  // (b) the second create at the first's rename.
  outlived_run();
  g_before_rename = inner_create;
  boundary::Map one;
  why = "";
  const bool one_ok = boundary::create(g_path, 100, &one, &why);
  check(!g_inner_ok && strcmp(g_inner_why, "cannot lock the boundary file") == 0,
        "(b) a create at the first's rename did not fail by the old file's lock");
  check(one_ok, "(b) the first create failed when a second ran at its rename");
  check(one.fd >= 0 && same_file(one.fd, g_path), "(b) the first create's file is not at the path");
  check(no_new_left(), "(b) a .new file is left");
  release(one);
  release(g_inner);
  g_inner_ok = false;

  // (c) a .new that a create killed mid-way left, full of old bytes.
  {
    char part[1100];
    snprintf(part, sizeof part, "%s.new", g_path);
    const int fd = open(part, O_RDWR | O_CREAT | O_TRUNC, 0600);
    check(fd >= 0 && ftruncate(fd, boundary::kFileBytes) == 0, "(c) cannot make the left .new");
    if (fd >= 0) {
      void* p = mmap(nullptr, boundary::kFileBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
      if (p != MAP_FAILED) {
        memset(p, 0xA5, boundary::kFileBytes);
        munmap(p, boundary::kFileBytes);
      }
      close(fd);
    }
    boundary::Map m;
    check(boundary::create(g_path, 100, &m, &why), "(c) the create after a left .new failed");
    if (m.control != nullptr) {
      uint32_t dirty = 0;
      for (uint32_t at = 0; at < boundary::kFileBytes; at += 997) dirty += m.base[at] == 0xA5;
      check(dirty == 0 && boundary::load(m.control->frame_seq) == 0u &&
                boundary::load(m.control->app_request) == 0u,
            "(c) the new run's file kept the left .new's bytes");
    }
    check(no_new_left(), "(c) a .new file is left");
    release(m);
  }

  // (d) 4 processes at once, 200 iterations: each time exactly one create passes. The winner
  // keeps its file (and lock) until every racer has answered, then ends - the next iteration's
  // "app died".
  if (failures != 0) return 1;
  unlink(g_path);
  constexpr int kRacers = 4, kIterations = 200;
  int both = 0, none = 0;
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    int results[2], hold[2], go[2];
    if (pipe(results) != 0 || pipe(hold) != 0 || pipe(go) != 0) {
      check(false, "(d) pipe");
      break;
    }
    pid_t pids[kRacers];
    for (int i = 0; i < kRacers; ++i) {
      pids[i] = fork();
      if (pids[i] == 0) {
        close(results[0]);
        close(hold[1]);
        close(go[1]);
        char c;
        if (read(go[0], &c, 1) < 0) _exit(3);  // all start together: the parent closes `go`
        boundary::Map m;
        const char* w = "";
        const char ok = boundary::create(g_path, 100, &m, &w) ? 'y' : 'n';
        if (write(results[1], &ok, 1) != 1) _exit(3);
        if (read(hold[0], &c, 1) < 0) _exit(3);  // hold the file until the parent closes `hold`
        _exit(0);
      }
    }
    close(results[1]);
    close(hold[0]);
    close(go[0]);
    close(go[1]);
    int passed = 0;
    for (int i = 0; i < kRacers; ++i) {
      char c = 'n';
      if (read(results[0], &c, 1) != 1) c = '?';
      passed += c == 'y';
    }
    close(hold[1]);
    close(results[0]);
    for (int i = 0; i < kRacers; ++i) waitpid(pids[i], nullptr, 0);
    if (passed > 1) ++both;
    if (passed == 0) ++none;
  }
  if (both != 0) {
    printf("FAIL create_race: (d) more than one create passed in %d of %d iterations\n", both, kIterations);
    ++failures;
  }
  if (none != 0) {
    printf("FAIL create_race: (d) no create passed in %d of %d iterations\n", none, kIterations);
    ++failures;
  }
  check(no_new_left(), "(d) a .new file is left");
  unlink(g_path);
  if (failures != 0) return 1;
  printf("PASS create_race\n");
  return 0;
}
