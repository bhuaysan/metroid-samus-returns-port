// Where one thread is off the CPU (#302): the wall time of a marked call less the thread's CPU
// time in it, by cause, and for a marked section as a whole the time the thread was runnable but
// not running (/proc/thread-self/schedstat) and its context switches and page faults
// (getrusage). Off unless `on` is set; then a mark costs one thread-local test. The sums are
// written by the one thread that is in a section.
#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#ifndef RUSAGE_THREAD
#define RUSAGE_THREAD 1
#endif

namespace blocked {

enum Cause {
  kPlanWait,    // once::Ahead::take: the plan is not ready
  kPlanGive,    // once::Ahead::submit: the lock and the wake-up
  kSubmitLock,  // the queue's mutex
  kSubmit,      // vkQueueSubmit2
  kFence,       // vkWaitForFences, vkGetFenceStatus, vkResetFences
  kMemory,      // vkAllocateMemory, vkMapMemory, vkFreeMemory
  kDescriptor,  // vk*Descriptor*
  kCommandBuffer,  // vkBegin/EndCommandBuffer, vkResetCommandPool
  kCreate,      // vkCreate*, vkDestroy*
  kCmd,         // vkCmd*: recording
  kOtherVk,     // every other Vulkan call
  kCauses
};

inline const char* name(int c) {
  static const char* const n[kCauses] = {"plan-wait", "plan-give", "queue-lock", "submit",
                                         "fence",     "memory",    "descriptor", "cmdbuf",
                                         "create",    "cmd",       "vk-other"};
  return n[c];
}

struct Sum {
  uint64_t count = 0, off_ns = 0, delay_ns = 0, longest_ns = 0, sleeps = 0;
};
// The section as a whole.
struct Total {
  uint64_t count = 0, wall_ns = 0, off_ns = 0, delay_ns = 0;
  uint64_t voluntary = 0, involuntary = 0, major = 0, minor = 0;
};

inline uint64_t tmp[12];  // TEMP
inline bool on = false;  // set before the threads that would be measured start
inline thread_local bool here = false;
inline Sum sums[kCauses];
inline Total total;
inline thread_local int schedstat_fd = -1;

inline uint64_t clock_ns(clockid_t id) {
  timespec t;
  clock_gettime(id, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

// The thread's time runnable and waiting for a CPU, ns; 0 where the file is not there.
inline uint64_t run_delay_ns() {
  if (schedstat_fd < 0) schedstat_fd = open("/proc/thread-self/schedstat", O_RDONLY | O_CLOEXEC);
  char line[96];
  const ssize_t n = schedstat_fd < 0 ? -1 : pread(schedstat_fd, line, sizeof line - 1, 0);
  if (n <= 0) return 0;
  line[n] = '\0';
  char* second = nullptr;
  strtoull(line, &second, 10);
  return strtoull(second, nullptr, 10);
}

struct Mark {
  uint64_t wall = 0, cpu = 0, delay = 0;
  rusage use = {};
  void take(bool scheduler) {
    if (scheduler) delay = run_delay_ns(), getrusage(RUSAGE_THREAD, &use);
    wall = clock_ns(CLOCK_MONOTONIC);
    cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID);
  }
};
inline uint64_t off_between(const Mark& a, const Mark& b) {
  const uint64_t w = b.wall - a.wall, c = b.cpu - a.cpu;
  return w > c ? w - c : 0;
}

// One call that may block. Without scheduler numbers for kCmd, which is called too often.
class Scope {
 public:
  explicit Scope(Cause c) : cause_(c), live_(here) {
    if (live_) from_.take(cause_ != kCmd);
  }
  ~Scope() {
    if (!live_) return;
    Mark to;
    to.take(cause_ != kCmd);
    Sum& s = sums[cause_];
    const uint64_t off = off_between(from_, to);
    ++s.count;
    s.off_ns += off;
    s.delay_ns += to.delay - from_.delay;
    s.sleeps += uint64_t(to.use.ru_nvcsw - from_.use.ru_nvcsw);
    if (off > s.longest_ns) s.longest_ns = off;
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  Cause cause_;
  bool live_;
  Mark from_;
};

// The calling thread's marked section: the calls in it are counted.
class Section {
 public:
  Section() : live_(on) {
    if (!live_) return;
    from_.take(true);
    here = true;
  }
  ~Section() {
    if (!live_) return;
    here = false;
    Mark to;
    to.take(true);
    ++total.count;
    total.wall_ns += to.wall - from_.wall;
    total.off_ns += off_between(from_, to);
    total.delay_ns += to.delay - from_.delay;
    total.voluntary += uint64_t(to.use.ru_nvcsw - from_.use.ru_nvcsw);
    total.involuntary += uint64_t(to.use.ru_nivcsw - from_.use.ru_nivcsw);
    total.major += uint64_t(to.use.ru_majflt - from_.use.ru_majflt);
    total.minor += uint64_t(to.use.ru_minflt - from_.use.ru_minflt);
  }
  Section(const Section&) = delete;
  Section& operator=(const Section&) = delete;

 private:
  bool live_;
  Mark from_;
};

inline void reset() {
  for (Sum& s : sums) s = Sum();
  total = Total();
}

// One line: the section, then each cause that was called as "name count/blocked ms (of which
// runnable ms, sleeps, longest ms)", then what the causes leave of the blocked and the runnable
// time.
inline int format(char* out, size_t n, unsigned second) {
  uint64_t off = 0, delay = 0, sleeps = 0;
  int k = snprintf(out, n,
                   "BLOCKED %u s: sections %llu, wall %.1f ms, blocked %.1f ms, runnable %.1f ms, "
                   "switches %llu+%llu, faults %llu+%llu |",
                   second, (unsigned long long)total.count, double(total.wall_ns) / 1e6,
                   double(total.off_ns) / 1e6, double(total.delay_ns) / 1e6,
                   (unsigned long long)total.voluntary, (unsigned long long)total.involuntary,
                   (unsigned long long)total.major, (unsigned long long)total.minor);
  for (int c = 0; c < kCauses && k >= 0 && size_t(k) < n; ++c) {
    const Sum& s = sums[c];
    off += s.off_ns, delay += s.delay_ns, sleeps += s.sleeps;
    if (s.count != 0)
      k += snprintf(out + k, n - size_t(k), " %s %llu/%.1f (%.1f, %llu, %.2f)", name(c),
                    (unsigned long long)s.count, double(s.off_ns) / 1e6, double(s.delay_ns) / 1e6,
                    (unsigned long long)s.sleeps, double(s.longest_ns) / 1e6);
  }
  if (k >= 0 && size_t(k) < n)
    k += snprintf(out + k, n - size_t(k), " | rest %.1f (runnable %.1f, sleeps %lld)",
                  (double(total.off_ns) - double(off)) / 1e6,
                  (double(total.delay_ns) - double(delay)) / 1e6,
                  (long long)total.voluntary - (long long)sleeps);
  return k;
}

}  // namespace blocked
