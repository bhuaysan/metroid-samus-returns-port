// capture_shape.h. Page addresses are printed as r<range>+0x<offset>: the index of the guest range
// of the linear heap that holds the page (a commit, in address order) and the page's offset in it.
#include "capture_shape.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../guest/guest.h"
#include "../guest/ranges.h"

namespace capture_shape {
namespace {

constexpr uint32_t kMax = 0x8000;   // the linear heap's pages
constexpr uint32_t kStreaks = 6;
constexpr uint32_t kStreak[kStreaks] = {1, 2, 3, 4, 8, 16};

uint32_t g_base = 0, g_pages = 0;

struct Page {
  uint16_t faulted_frames, changed_frames;   // frames of the window with a fault / a change
  uint16_t history;                          // bit k: changed k + 1 frames ago
  uint8_t faults, guards, changes;           // in this frame
};
Page g_page[kMax];

constexpr uint32_t kSizes = 7;   // pages a call: 1, 2, 3-4, 5-8, 9-16, 17-32, more
struct Totals {
  uint32_t frames, faults, calls[2], call_pages[2], sizes[2][kSizes], passes, compared, changed;
  uint32_t fault_pages, refault_pages, reguard_pages, changed_pages, written_again;
  uint32_t streak[kStreaks], streak_changed[kStreaks];
  uint64_t bytes, fault_ns, call_ns[2];
};
Totals g_t;

uint64_t now() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

uint32_t size_bucket(uint32_t n) {
  uint32_t b = 0;
  for (uint32_t top = 1; b + 1 < kSizes && n > top; top *= 2) ++b;
  return b;
}

// --- the time of a fault and of an mprotect -----------------------------------------------------
// On a scratch region outside the guest's: N times read-only, one store that faults (the handler
// makes the page writable again), and the pair of calls alone. The fault (trap, signal delivery,
// return) is the first less the second.
uint8_t* g_scratch = nullptr;
void on_scratch(int, siginfo_t* info, void*) {
  const uintptr_t at = reinterpret_cast<uintptr_t>(info->si_addr) & ~uintptr_t(0xFFF);
  if (at != reinterpret_cast<uintptr_t>(g_scratch + 0x1000) ||
      mprotect(reinterpret_cast<void*>(at), 0x1000, PROT_READ | PROT_WRITE) != 0)
    _exit(2);
}

void calibrate() {
  constexpr uint32_t kN = 2000, kSpan = 64 * 0x1000;
  void* at = mmap(nullptr, kSpan, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (at == MAP_FAILED) return;
  g_scratch = static_cast<uint8_t*>(at);
  memset(g_scratch, 1, kSpan);
  struct sigaction sa{}, old{};
  sa.sa_sigaction = on_scratch;
  sa.sa_flags = SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  if (sigaction(SIGSEGV, &sa, &old) != 0) return;
  uint64_t pair[4] = {};
  const uint32_t pages[4] = {1, 4, 16, 62};
  for (uint32_t k = 0; k < 4; ++k) {
    const uint64_t t0 = now();
    for (uint32_t i = 0; i < kN; ++i) {
      mprotect(g_scratch + 0x1000, pages[k] * 0x1000, PROT_READ);
      mprotect(g_scratch + 0x1000, pages[k] * 0x1000, PROT_READ | PROT_WRITE);
    }
    pair[k] = now() - t0;
  }
  const uint64_t t0 = now();
  for (uint32_t i = 0; i < kN; ++i) {
    mprotect(g_scratch + 0x1000, 0x1000, PROT_READ);
    *static_cast<volatile uint8_t*>(g_scratch + 0x1000) = uint8_t(i);
  }
  const uint64_t faulted = now() - t0;
  sigaction(SIGSEGV, &old, nullptr);
  munmap(at, kSpan);
  fprintf(stderr,
          "guest: TRACK calibration: mprotect us a call over 1/4/16/62 pages of one mapping "
          "%.2f/%.2f/%.2f/%.2f, a write fault (trap, signal, mprotect of 1 page, return) %.2f us\n",
          double(pair[0]) / (2e3 * kN), double(pair[1]) / (2e3 * kN), double(pair[2]) / (2e3 * kN),
          double(pair[3]) / (2e3 * kN), double(faulted - pair[0] / 2) / (1e3 * kN));
}

// --- what the kernel offers this process --------------------------------------------------------
// userfaultfd with write protection and PAGEMAP_SCAN, asked in a child: a filtered system call
// would end the process that makes it.
void kernel_probe() {
  const pid_t child = fork();
  if (child == 0) {
    char line[200];
    constexpr int kUserModeOnly = 1;
    const long fd = syscall(__NR_userfaultfd, O_CLOEXEC | kUserModeOnly);
    if (fd < 0) {
      snprintf(line, sizeof line, "userfaultfd: errno %d", errno);
    } else {
      struct {
        uint64_t api, features, ioctls;
      } api = {0xAA, 0, 0};
      const int r = ioctl(int(fd), 0xC018AA3Fu, &api);   // UFFDIO_API
      // Feature bit 0: UFFD_FEATURE_PAGEFAULT_FLAG_WP.
      snprintf(line, sizeof line, "userfaultfd: opens, UFFDIO_API %s, features 0x%llx, write protect %s",
               r == 0 ? "answers" : "fails", static_cast<unsigned long long>(api.features),
               r == 0 && (api.features & 1) != 0 ? "yes" : "no");
    }
    fprintf(stderr, "guest: TRACK kernel %s\n", line);
    const int pm = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    struct {
      uint64_t size, flags, start, end, walk_end, vec, vec_len, max_pages, category_inverted,
          category_mask, category_anyof_mask, return_mask;
    } scan = {};
    scan.size = sizeof scan;
    const int r = pm < 0 ? -1 : ioctl(pm, 0xC0606610u, &scan);   // PAGEMAP_SCAN, an empty range
    fprintf(stderr, "guest: TRACK kernel pagemap %s, PAGEMAP_SCAN %s (errno %d)\n",
            pm < 0 ? "closed" : "opens", r >= 0 ? "answers" : "no", r >= 0 ? 0 : errno);
    _exit(0);
  }
  int status = 0;
  if (child > 0 && waitpid(child, &status, 0) == child && WIFSIGNALED(status))
    fprintf(stderr, "guest: TRACK kernel probe ended by signal %d\n", WTERMSIG(status));
}

// --- the window's report ------------------------------------------------------------------------
// The linear heap's guest ranges, to name a page: the range that holds it, numbered among the
// heap's ranges in address order, and the offset in it; "r65535" for a page in no range.
struct Name {
  uint32_t range, offset;
};
bool linear(uint32_t k, uint32_t* base, uint32_t* len) {
  bool writable = false;
  guest_range_get(k, base, len, &writable);
  return *base >= g_base && *base < g_base + g_pages * 0x1000;
}
Name name(uint32_t i) {
  const uint32_t addr = g_base + i * 0x1000;
  for (uint32_t k = 0; k < guest_range_count(); ++k) {
    uint32_t base = 0, len = 0;
    if (!linear(k, &base, &len) || addr < base || addr - base >= len) continue;
    Name n = {0, addr - base};
    for (uint32_t j = 0; j < guest_range_count(); ++j) {
      uint32_t other = 0, size = 0;
      if (linear(j, &other, &size) && other < base) ++n.range;
    }
    return n;
  }
  return Name{0xFFFF, i * 0x1000};
}

// The mappings of the linear heap's addresses (/proc/self/maps), 0 if unreadable.
uint32_t mappings() {
  FILE* f = fopen("/proc/self/maps", "r");
  if (f == nullptr) return 0;
  char line[256];
  uint32_t n = 0;
  while (fgets(line, sizeof line, f) != nullptr) {
    unsigned long from = 0, to = 0;
    if (sscanf(line, "%lx-%lx", &from, &to) == 2 && to > g_base && from < g_base + g_pages * 0x1000)
      ++n;
  }
  fclose(f);
  return n;
}

constexpr uint32_t kClasses = 6;   // a page's share of the window's frames with a fault
uint32_t share(uint32_t frames) {
  if (frames == g_t.frames) return 5;
  const uint32_t percent = frames * 100 / g_t.frames;
  return percent >= 90 ? 4 : percent >= 75 ? 3 : percent >= 50 ? 2 : percent >= 25 ? 1 : 0;
}

void report(uint32_t last) {
  const Totals& t = g_t;
  const double f = t.frames;
  fprintf(stderr,
          "guest: TRACK frames %u-%u, per frame: %.1f faults (%.1f us in the handler each), "
          "mprotect to writable %.1f calls %.1f pages %.2f us a call, to read-only %.1f calls %.1f "
          "pages %.2f us a call, %.1f compare passes, %.1f pages compared, %.1f found changed, "
          "%.0f bytes changed\n",
          last + 1 - t.frames, last, t.faults / f, t.faults ? double(t.fault_ns) / 1e3 / t.faults : 0.0,
          t.calls[0] / f, t.call_pages[0] / f, t.calls[0] ? double(t.call_ns[0]) / 1e3 / t.calls[0] : 0.0,
          t.calls[1] / f, t.call_pages[1] / f, t.calls[1] ? double(t.call_ns[1]) / 1e3 / t.calls[1] : 0.0,
          t.passes / f, t.compared / f, t.changed / f, double(t.bytes) / f);
  for (int k = 0; k < 2; ++k)
    fprintf(stderr,
            "guest: TRACK pages a call to %s, calls per frame: 1: %.1f, 2: %.1f, 3-4: %.1f, 5-8: "
            "%.1f, 9-16: %.1f, 17-32: %.1f, more: %.1f\n",
            k == 0 ? "writable" : "read-only", t.sizes[k][0] / f, t.sizes[k][1] / f,
            t.sizes[k][2] / f, t.sizes[k][3] / f, t.sizes[k][4] / f, t.sizes[k][5] / f,
            t.sizes[k][6] / f);
  fprintf(stderr,
          "guest: TRACK per frame: %.1f pages faulted, %.1f of them faulted again in the frame, "
          "%.1f pages protected more than once, %.1f pages changed, %.1f changes beyond a page's "
          "first in the frame; %u mappings in the linear heap at the end\n",
          t.fault_pages / f, t.refault_pages / f, t.reguard_pages / f, t.changed_pages / f,
          t.written_again / f, mappings());
  for (uint32_t s = 0; s < kStreaks; ++s)
    fprintf(stderr,
            "guest: TRACK changed in each of the last %u frames: %.1f pages a frame, %.1f of them "
            "changed again\n",
            kStreak[s], t.streak[s] / f, t.streak_changed[s] / f);
  uint32_t pages[kClasses] = {}, changed[kClasses] = {};
  for (uint32_t i = 0; i < g_pages; ++i) {
    const Page& p = g_page[i];
    if (p.faulted_frames == 0) continue;
    const uint32_t c = share(p.faulted_frames);
    ++pages[c];
    changed[c] += p.changed_frames;
  }
  static const char* const kName[kClasses] = {"1-24 %", "25-49 %", "50-74 %", "75-89 %", "90-99 %", "all"};
  for (uint32_t c = 0; c < kClasses; ++c)
    fprintf(stderr, "guest: TRACK pages faulting in %s of the frames: %u, changed in %.1f %% of the frames\n",
            kName[c], pages[c], pages[c] ? 100.0 * changed[c] / (pages[c] * f) : 0.0);
  // The runs of neighbouring pages that faulted in at least 90 % of the frames.
  constexpr uint32_t kLengths = 7, kListed = 48;
  uint32_t lengths[kLengths] = {}, runs = 0;
  for (uint32_t i = 0; i < g_pages; ++i) {
    if (g_page[i].faulted_frames == 0 || share(g_page[i].faulted_frames) < 4) continue;
    uint32_t n = 0, changes = 0;
    const Name at = name(i);
    for (; i + n < g_pages && g_page[i + n].faulted_frames != 0 && share(g_page[i + n].faulted_frames) >= 4; ++n)
      changes += g_page[i + n].changed_frames;
    ++lengths[size_bucket(n)];
    if (runs++ < kListed)
      fprintf(stderr, "guest: TRACK hot run r%u+0x%06x, %u pages, changed in %.0f %%\n", at.range,
              at.offset, n, 100.0 * changes / (n * f));
    i += n - 1;
  }
  fprintf(stderr, "guest: TRACK hot runs: %u; by pages: 1: %u, 2: %u, 3-4: %u, 5-8: %u, 9-16: %u, 17-32: %u, more: %u\n",
          runs, lengths[0], lengths[1], lengths[2], lengths[3], lengths[4], lengths[5], lengths[6]);
}

}  // namespace

void start(uint32_t base, uint32_t pages) {
  g_base = base;
  g_pages = pages < kMax ? pages : kMax;
  calibrate();
  kernel_probe();
}

void fault(uint32_t i, uint64_t ns) {
  ++g_t.faults;
  g_t.fault_ns += ns;
  if (i < g_pages && g_page[i].faults < 255) ++g_page[i].faults;
}

void protect(uint32_t i, uint32_t n, bool read_only, uint64_t ns) {
  const int k = read_only ? 1 : 0;
  ++g_t.calls[k];
  g_t.call_pages[k] += n;
  g_t.call_ns[k] += ns;
  ++g_t.sizes[k][size_bucket(n)];
  for (; read_only && n != 0 && i < g_pages; ++i, --n)
    if (g_page[i].guards < 255) ++g_page[i].guards;
}

void pass() { ++g_t.passes; }

void compared(uint32_t i, uint32_t bytes) {
  ++g_t.compared;
  if (bytes == 0) return;
  ++g_t.changed;
  g_t.bytes += bytes;
  if (i < g_pages && g_page[i].changes < 255) ++g_page[i].changes;
}

void frame(uint32_t number) {
  ++g_t.frames;
  for (uint32_t i = 0; i < g_pages; ++i) {
    Page& p = g_page[i];
    const bool changed = p.changes != 0;
    if (p.faults != 0) {
      ++g_t.fault_pages;
      ++p.faulted_frames;
      if (p.faults > 1) ++g_t.refault_pages;
    }
    if (p.guards > 1) ++g_t.reguard_pages;
    if (changed) {
      ++g_t.changed_pages;
      ++p.changed_frames;
      g_t.written_again += p.changes - 1u;
    }
    for (uint32_t s = 0; s < kStreaks; ++s) {
      const uint32_t mask = (1u << kStreak[s]) - 1;
      if ((p.history & mask) == mask) {
        ++g_t.streak[s];
        if (changed) ++g_t.streak_changed[s];
      }
    }
    p.history = uint16_t(p.history << 1 | (changed ? 1 : 0));
    p.faults = p.guards = p.changes = 0;
  }
  if (g_t.frames < kWindow) return;
  report(number);
  memset(&g_t, 0, sizeof g_t);
  for (uint32_t i = 0; i < g_pages; ++i) g_page[i].faulted_frames = g_page[i].changed_frames = 0;
}

}  // namespace capture_shape
