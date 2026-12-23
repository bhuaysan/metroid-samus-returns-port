// vsync.h: the thread that asks the choreographer for a callback at every vsync while wanted.
// The newest timeline is published through a sequence counter: the reader never blocks, and the
// writer never waits for a reader.
#include "vsync.h"

#include <time.h>

#include <atomic>
#include <mutex>
#include <thread>

namespace vsync {
namespace {

std::atomic<uint32_t> g_seq{0};  // odd while the values below are written
std::atomic<int64_t> g_deadline{0}, g_expected{0}, g_at{0};  // g_at: the callback's time
std::atomic<uint32_t> g_count{0};
std::atomic<bool> g_wanted{false};
std::atomic<void*> g_looper{nullptr};
const Api* g_api = nullptr;

int64_t now_ns() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

void callback(const void* data, void* posted) {
  *static_cast<bool*>(posted) = false;
  const size_t n = g_api->length(data);
  if (n == 0) return;
  g_seq.fetch_add(1);
  g_deadline.store(g_api->deadline(data, 0));
  g_expected.store(g_api->expected(data, 0));
  g_count.store(uint32_t(n));
  g_at.store(now_ns());
  g_seq.fetch_add(1);
}

void run() {
  g_looper.store(g_api->prepare());
  void* const choreographer = g_api->instance();
  bool posted = false;
  for (;;) {
    if (g_wanted.load() && !posted) {
      posted = true;
      g_api->post(choreographer, callback, &posted);
    }
    g_api->poll();
  }
}

}  // namespace

bool start(int wait_ms) {
  static std::once_flag once;
  std::call_once(once, [] {
    g_api = api();
    if (g_api != nullptr) std::thread(run).detach();
  });
  if (g_api == nullptr) return false;
  const int64_t from = now_ns();
  g_wanted.store(true);
  if (void* looper = g_looper.load()) g_api->wake(looper);
  while (g_at.load() < from) {
    if (now_ns() - from >= int64_t(wait_ms) * 1000000) return false;
    const timespec ms = {0, 1000000};
    nanosleep(&ms, nullptr);
  }
  return true;
}

void stop() { g_wanted.store(false); }

bool latest(Timeline* t) {
  for (int attempt = 0; attempt < 4; ++attempt) {
    const uint32_t before = g_seq.load();
    if ((before & 1) != 0) continue;
    const Timeline got = {g_deadline.load(), g_expected.load(), g_count.load()};
    const int64_t at = g_at.load();
    if (g_seq.load() != before) continue;
    if (at == 0 || now_ns() - at > kStaleNs) return false;
    *t = got;
    return true;
  }
  return false;  // being written again and again: not waited for
}

}  // namespace vsync
