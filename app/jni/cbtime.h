// How long the audio sink's data callback takes (audio.cpp on_data), as p50, p95 and max. The
// callback may take no lock (audio.cpp), so its times go into a histogram of relaxed atomic
// counters, one per microsecond, and its largest time into an atomic the render thread takes and
// resets: the render thread copies the counters at each window's start and end, and the quantiles
// come from the difference. A time of kBuckets - 1 us or more is counted in the last bucket (its
// quantile reads as that bound); the max is exact.
#ifndef APP_JNI_CBTIME_H
#define APP_JNI_CBTIME_H

#include <stdint.h>

#include <atomic>

namespace cbtime {

constexpr int kBuckets = 4096;  // 1 us each, the last one 4095 us and more

struct Histogram {
  std::atomic<uint32_t> n[kBuckets] = {};
  std::atomic<uint32_t> max_us{0};  // the largest since the last take_max()
  void add(uint64_t ns) {
    const uint64_t us = ns / 1000;
    n[us >= uint64_t(kBuckets) ? kBuckets - 1 : us].fetch_add(1, std::memory_order_relaxed);
    const uint32_t v = us > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(us);
    uint32_t m = max_us.load(std::memory_order_relaxed);
    while (v > m && !max_us.compare_exchange_weak(m, v, std::memory_order_relaxed)) {
    }
  }
  void copy(uint32_t* out) const {
    for (int i = 0; i < kBuckets; ++i) out[i] = n[i].load(std::memory_order_relaxed);
  }
  uint32_t take_max() { return max_us.exchange(0, std::memory_order_relaxed); }
};

struct Stats {
  uint32_t count = 0, p50 = 0, p95 = 0;  // us
};

// The callbacks counted between two copies (`before` may be null: from zero), and the times at
// or below which half and 95 % of them fell.
inline Stats stats(const uint32_t* now, const uint32_t* before) {
  Stats s;
  for (int i = 0; i < kBuckets; ++i) s.count += now[i] - (before != nullptr ? before[i] : 0);
  if (s.count == 0) return s;
  const uint64_t half = (uint64_t(s.count) + 1) / 2, most = (uint64_t(s.count) * 95 + 99) / 100;
  uint64_t seen = 0;
  bool got50 = false;
  for (int i = 0; i < kBuckets; ++i) {
    seen += now[i] - (before != nullptr ? before[i] : 0);
    if (!got50 && seen >= half) s.p50 = uint32_t(i), got50 = true;
    if (seen >= most) {
      s.p95 = uint32_t(i);
      break;
    }
  }
  return s;
}

}  // namespace cbtime

#endif  // APP_JNI_CBTIME_H
