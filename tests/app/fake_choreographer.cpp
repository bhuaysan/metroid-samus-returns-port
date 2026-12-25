// vsync.h's functions on the host (fake::choreographer): a looper of its own and a vsync on the
// fake display's refreshes (fake_platform.cpp: every 16.67 ms of CLOCK_MONOTONIC from 0, a
// composition 8 ms before each), three timelines a callback.
#include <time.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "fake.h"
#include "vsync.h"

namespace {

constexpr int64_t kRefresh = 16666667, kLatency = 8000000;
std::atomic<int> g_mode{0};
std::atomic<int64_t> g_until{INT64_MAX};  // mode 3: no callback from then on

int64_t mono() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

std::mutex& g_mu = *new std::mutex;  // never destroyed: the vsync thread waits on them at exit
std::condition_variable& g_cv = *new std::condition_variable;
bool g_woken = false;
void (*g_callback)(const void*, void*) = nullptr;  // posted, not run yet
void* g_arg = nullptr;

struct Data {
  int64_t first;  // the first timeline's expected present
};

void poll() {
  std::unique_lock<std::mutex> l(g_mu);
  const bool runs = g_callback != nullptr && g_mode.load() != 2 && mono() < g_until.load();
  if (runs) {
    const int64_t vsync = (mono() / kRefresh + 1) * kRefresh;
    if (g_cv.wait_for(l, std::chrono::nanoseconds(vsync - mono()), [] { return g_woken; })) {
      g_woken = false;
      return;
    }
    const Data d = {((mono() + kLatency) / kRefresh + 1) * kRefresh};
    void (*callback)(const void*, void*) = g_callback;
    g_callback = nullptr;
    l.unlock();
    callback(&d, g_arg);
    return;
  }
  g_cv.wait(l, [] { return g_woken; });
  g_woken = false;
}

const vsync::Api kApi = {
    [] { return static_cast<void*>(&g_mu); },
    poll,
    [](void*) {
      std::lock_guard<std::mutex> l(g_mu);
      g_woken = true;
      g_cv.notify_all();
    },
    [] { return static_cast<void*>(&g_cv); },
    [](void*, void (*callback)(const void*, void*), void* arg) {
      std::lock_guard<std::mutex> l(g_mu);
      g_callback = callback, g_arg = arg;
    },
    [](const void*) { return size_t(3); },
    [](const void* d, size_t i) { return static_cast<const Data*>(d)->first + int64_t(i) * kRefresh; },
    [](const void* d, size_t i) {
      return static_cast<const Data*>(d)->first + int64_t(i) * kRefresh - kLatency;
    },
};

}  // namespace

namespace vsync {
const Api* api() { return g_mode.load() == 0 ? nullptr : &kApi; }
}  // namespace vsync

namespace fake {
void choreographer(int mode, int stops_after_ms) {
  g_mode.store(mode);
  g_until.store(stops_after_ms == 0 ? INT64_MAX : mono() + int64_t(stops_after_ms) * 1000000);
}
bool has_choreographer() { return g_mode.load() != 0; }
}  // namespace fake
