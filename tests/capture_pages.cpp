// runtime/hle/capture_pages.h on the host (tests/guest/run.sh), against the mappings the kernel
// lists in /proc/self/maps: pages kept apart stay one mapping each through every change of
// protection, and a change of a run of pages changes those pages and no others (issue #331).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "capture_pages.h"

#define CHECK(c) \
  do {           \
    if (!(c)) {  \
      printf("FAIL capture_pages.cpp:%d: %s\n", __LINE__, #c); \
      exit(1);   \
    }            \
  } while (0)

constexpr uint32_t kPages = 64;
static uint8_t* base;
static uint32_t page_size;

// The mappings over [base, base + kPages pages), and their protections into `prot` ('w' or 'r' a page).
static uint32_t mappings(char* prot) {
  FILE* f = fopen("/proc/self/maps", "r");
  CHECK(f != nullptr);
  char line[512], mode[8];
  unsigned long from = 0, to = 0;
  uint32_t n = 0;
  const unsigned long lo = reinterpret_cast<unsigned long>(base), hi = lo + kPages * page_size;
  while (fgets(line, sizeof line, f) != nullptr) {
    if (sscanf(line, "%lx-%lx %7s", &from, &to, mode) != 3 || to <= lo || from >= hi) continue;
    ++n;
    for (unsigned long at = from < lo ? lo : from; at < to && at < hi; at += page_size)
      prot[(at - lo) / page_size] = mode[1] == 'w' ? 'w' : 'r';
  }
  fclose(f);
  prot[kPages] = 0;
  return n;
}

static void protect(uint32_t from, uint32_t n, int prot) {
  CHECK(mprotect(base + from * page_size, n * page_size, prot) == 0);
}

int main() {
  page_size = uint32_t(sysconf(_SC_PAGESIZE));
  CHECK(page_size == 4096);   // apart() keeps 4 KiB pages
  // A guard page on each side, so that no neighbour merges with the region.
  uint8_t* all = static_cast<uint8_t*>(
      mmap(nullptr, (kPages + 2) * page_size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  CHECK(all != MAP_FAILED);
  base = all + page_size;
  protect(0, kPages, PROT_READ | PROT_WRITE);
  memset(base, 1, kPages * page_size);
  char prot[kPages + 1];
  CHECK(mappings(prot) == 1);
  for (uint32_t i = 0; i < kPages; ++i) CHECK(capture_pages::apart(i, base + i * page_size));
  CHECK(mappings(prot) == kPages);
  protect(0, kPages, PROT_READ);
  CHECK(mappings(prot) == kPages);
  CHECK(strspn(prot, "r") == kPages);
  // Runs opened and closed again, as the write tracking does.
  protect(3, 5, PROT_READ | PROT_WRITE);
  protect(9, 1, PROT_READ | PROT_WRITE);
  CHECK(mappings(prot) == kPages);
  for (uint32_t i = 0; i < kPages; ++i) CHECK(prot[i] == ((i >= 3 && i < 8) || i == 9 ? 'w' : 'r'));
  protect(3, 5, PROT_READ);
  CHECK(mappings(prot) == kPages);
  for (uint32_t i = 0; i < kPages; ++i) CHECK(prot[i] == (i == 9 ? 'w' : 'r'));
  protect(0, kPages, PROT_READ | PROT_WRITE);
  CHECK(mappings(prot) == kPages);
  memset(base, 2, kPages * page_size);
  puts("PASS capture_pages");
  return 0;
}
