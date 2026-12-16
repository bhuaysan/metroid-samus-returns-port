// Host test of boundary::create() on a path that is already in use: an app that creates the file
// while an earlier run still has it mapped - the RG DS's BACK and an immediate am start, where
// the new activity's run starts before the old one is released. The second create must fail by
// the lock and leave the first mapping whole: the
// old create opened with O_TRUNC before it took the lock, so the file shrank to 0 bytes under
// the first mapping, and touching it then raised SIGBUS (this process dies, the test fails).
// After the first run has let go, a create on the same path starts from a zeroed control page.
// t_create <scratch dir>. Prints "PASS create" last, or "FAIL create: ..." and exits 1.
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "boundary.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL create: %s\n", what);
  ++failures;
}

void release(boundary::Map& m) {
  if (m.base != nullptr) munmap(m.base, boundary::kFileBytes);
  if (m.fd >= 0) close(m.fd);
  m = boundary::Map();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: t_create <scratch dir>\n");
    return 2;
  }
  char path[1024];
  snprintf(path, sizeof path, "%s/t_create.bin", argv[1]);
  unlink(path);
  const char* why = "";
  boundary::Map first;
  check(boundary::create(path, 100, &first, &why), "the first create failed");
  if (failures != 0) return 1;
  // The first run's state: frames published, the last page of the file written.
  boundary::store(first.control->frame_seq, 7u);
  first.base[boundary::kFileBytes - 1] = 0x5a;

  // A second create while the first holds the file (one process: flock(2) locks belong to the
  // open file description, so a second open conflicts here as in a second process).
  boundary::Map second;
  why = "";
  check(!boundary::create(path, 100, &second, &why), "a second create on a held file succeeded");
  check(strcmp(why, "cannot lock the boundary file") == 0, "the second create did not fail by the lock");
  release(second);
  struct stat st;
  check(stat(path, &st) == 0 && uint64_t(st.st_size) == boundary::kFileBytes,
        "the second create changed the file's size");
  // Every page of the first mapping is still backed by the file (a shrunk file: SIGBUS here).
  uint32_t sum = 0;
  for (uint32_t at = 0; at < boundary::kFileBytes; at += boundary::kPage) sum += first.base[at];
  check(first.base[boundary::kFileBytes - 1] == 0x5a, "the first mapping's last byte changed");
  check(boundary::load(first.control->magic) == boundary::kMagic &&
            boundary::load(first.control->frame_seq) == 7u,
        "the first mapping's control page changed");
  (void)sum;

  // Once the first run has let go, the path is created afresh: a zeroed control page.
  release(first);
  boundary::Map third;
  check(boundary::create(path, 100, &third, &why), "a create after the first was released failed");
  check(third.control != nullptr && boundary::load(third.control->frame_seq) == 0u &&
            third.base[boundary::kFileBytes - 1] == 0,
        "the new file kept the last run's contents");
  release(third);

  // The app is killed before its guest. The guest keeps its mapping (attach), the app's lock is
  // gone with the app, and the next app creates
  // the path again while that guest still runs. The guest's mapping stays whole - every page
  // backed, its control page its own (a shrunk file: SIGBUS here, this process dies) - and it
  // sees its app gone, which ends it by name. A new guest attaches the new run's file.
  boundary::Map app;
  check(boundary::create(path, 100, &app, &why), "the outlived app's create failed");
  boundary::Map guest;
  check(boundary::attach(path, &guest, &why), "the outliving guest's attach failed");
  if (failures != 0) return 1;
  boundary::store(guest.control->frame_seq, 9u);
  guest.base[boundary::kFileBytes - 1] = 0x77;
  check(!boundary::app_gone(guest), "the guest sees its app gone while the app lives");
  release(app);  // the app is killed: its descriptor closes, its lock goes
  boundary::Map next;
  check(boundary::create(path, 100, &next, &why), "the next app's create failed beside a guest");
  sum = 0;
  for (uint32_t at = 0; at < boundary::kFileBytes; at += boundary::kPage) sum += guest.base[at];
  check(guest.base[boundary::kFileBytes - 1] == 0x77 &&
            boundary::load(guest.control->magic) == boundary::kMagic &&
            boundary::load(guest.control->frame_seq) == 9u,
        "the outliving guest's mapping changed");
  check(boundary::app_gone(guest), "the outliving guest does not see its app gone");
  check(next.control != nullptr && boundary::load(next.control->frame_seq) == 0u &&
            next.base[boundary::kFileBytes - 1] == 0,
        "the next app's file kept the outlived run's contents");
  boundary::Map fresh;
  check(boundary::attach(path, &fresh, &why), "a new guest cannot attach the next app's file");
  if (failures != 0) return 1;
  boundary::store(next.control->frame_done, 3u);
  check(boundary::load(fresh.control->frame_done) == 3u &&
            boundary::load(guest.control->frame_done) != 3u,
        "the new guest does not map the next app's file alone");
  check(!boundary::app_gone(fresh), "the new guest sees its living app gone");
  struct stat left;
  char part[1100];
  snprintf(part, sizeof part, "%s.new", path);
  check(stat(part, &left) != 0, "the create left its .new file");
  // A second create while the next app holds the path still fails by the lock.
  boundary::Map again;
  check(!boundary::create(path, 100, &again, &why) &&
            strcmp(why, "cannot lock the boundary file") == 0,
        "a create beside the next app's run did not fail by the lock");
  release(again);
  check(boundary::load(fresh.control->frame_done) == 3u, "the refused create changed the file");
  release(fresh);
  release(guest);
  release(next);
  unlink(path);
  if (failures != 0) return 1;
  printf("PASS create\n");
  return 0;
}
