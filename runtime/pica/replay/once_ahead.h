// Draw-once's plans (once_feed.h) made ahead of the replay on a thread of their own (#272). The
// records are given in order, each as soon as it is there; the replay takes each one's plan
// before it replays it, and waits for it only when it is not ready. Without start() the plan is
// made by take() on its caller's thread. No GL.
//
// One thread calls everything here but the worker's own loop.
#pragma once

#include <stdint.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "once.h"
#include "once_feed.h"
#include "pica.h"

namespace once {

// One record's plan as take() hands it over.
struct Made {
  Plan plan;
  std::vector<Owed> owed_before;  // the mirrors it took as owed at the frame's start
  const char* refusal = nullptr;  // why it gave up on the frame
  uint64_t plan_ns = 0;           // to make it
  uint64_t wait_ns = 0;           // take() waited for the thread
};

class Ahead {
 public:
  Ahead() = default;
  Ahead(const Ahead&) = delete;
  Ahead& operator=(const Ahead&) = delete;
  ~Ahead();  // waits for the thread, which reads no record afterwards

  // Records that may be given before the first of them is taken.
  static constexpr uint32_t kSlots = 4;

  // From now on the plans are made on a thread of its own. Once, before the first submit().
  void start();
  bool threaded() const { return thread_.joinable(); }
  // The thread runs on the CPUs of `cpus` (bit n: CPU n, not 0) from its next record on (#302).
  // A failure to set it changes nothing.
  void cpus(uint32_t cpus) { cpus_.store(cpus, std::memory_order_relaxed); }
  // The thread's id, 0 while it has not started; for the tests.
  int tid() const { return tid_.load(); }
  // Feed::open(), before the first record, number `first`, is given.
  bool open(const pica::Gpu& gpu, const uint8_t* vram, const uint8_t* linear,
            uint32_t linear_bytes, uint32_t first) {
    next_ = taking_ = first;
    return feed_.open(gpu, vram, linear, linear_bytes);
  }
  bool opened() const { return feed_.opened(); }
  // Gives record `k` (`size` bytes, checked) to the thread. The bytes must stay as they are
  // until take(k) has returned, or this object is gone. Records go in order: any other than the
  // next one, or one more than kSlots untaken, is left to be given again.
  void submit(const uint8_t* frame, uint32_t size, uint32_t k);
  // The plan of record `k`, the next one to be taken, into *out.
  void take(const uint8_t* frame, uint32_t size, uint32_t k, Made* out);

 private:
  struct Job {
    const uint8_t* frame = nullptr;
    uint32_t size = 0;
    Made made;
  };
  void run();
  void make(const uint8_t* frame, uint32_t size, Made* out);
  // The thread runs at its caller's nice value, which may change during a run.
  void follow_nice();

  Feed feed_;  // the thread's once it runs
  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable given_, ready_;
  // Records given, planned and taken, counted from 0; job n is jobs_[n % kSlots].
  uint32_t given_n_ = 0, ready_n_ = 0, taken_n_ = 0;
  bool quit_ = false;
  Job jobs_[kSlots];
  // The records submit() and take() are given next. A take() of another one leaves the feed out
  // of step with the replay: every plan from then on gives up.
  uint32_t next_ = 0, taking_ = 0;
  bool broken_ = false;
  std::atomic<int> tid_{0};
  std::atomic<uint32_t> cpus_{0};
  int nice_ = 0;
};

}  // namespace once
