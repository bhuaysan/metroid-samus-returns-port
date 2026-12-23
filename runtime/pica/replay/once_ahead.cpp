// Draw-once's plans made ahead (once_ahead.h).
#include "once_ahead.h"

#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <chrono>

#include "../../shared/blocked.h"

namespace once {
namespace {

uint64_t now_ns() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

}  // namespace

Ahead::~Ahead() {
  if (!thread_.joinable()) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    quit_ = true;
  }
  given_.notify_one();
  thread_.join();
}

void Ahead::start() {
  if (thread_.joinable()) return;
  nice_ = getpriority(PRIO_PROCESS, 0);  // the new thread's too: it inherits it
  thread_ = std::thread(&Ahead::run, this);
}

void Ahead::make(const uint8_t* frame, uint32_t size, Made* out) {
  const uint64_t t0 = now_ns();
  out->refusal = feed_.plan(frame, size, &out->plan);
  out->owed_before = feed_.owed_before();
  out->plan_ns = now_ns() - t0;
  out->wait_ns = 0;
}

void Ahead::run() {
  tid_.store(int(syscall(SYS_gettid)));
  uint32_t on = 0;  // the CPUs asked for that are set
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    given_.wait(lock, [this] { return quit_ || ready_n_ != given_n_; });
    if (quit_) return;
    Job& j = jobs_[ready_n_ % kSlots];
    lock.unlock();
    if (const uint32_t want = cpus_.load(std::memory_order_relaxed); want != on) {
      cpu_set_t set;
      CPU_ZERO(&set);
      for (int c = 0; c < 32; ++c)
        if (want >> c & 1) CPU_SET(c, &set);
      sched_setaffinity(0, sizeof set, &set);
      on = want;
    }
    make(j.frame, j.size, &j.made);
    lock.lock();
    ++ready_n_;
    ready_.notify_one();
  }
}

void Ahead::follow_nice() {
  const int now = getpriority(PRIO_PROCESS, 0), tid = tid_.load();
  if (tid == 0 || now == nice_) return;
  if (setpriority(PRIO_PROCESS, id_t(tid), now) == 0) nice_ = now;
}

void Ahead::submit(const uint8_t* frame, uint32_t size, uint32_t k) {
  if (!thread_.joinable() || !feed_.opened()) return;
  follow_nice();
  if (k != next_) return;
  const blocked::Scope mark(blocked::kPlanGive);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (given_n_ - taken_n_ >= kSlots) return;
    Job& j = jobs_[given_n_ % kSlots];
    j.frame = frame, j.size = size;
    ++given_n_;
  }
  ++next_;
  given_.notify_one();
}

void Ahead::take(const uint8_t* frame, uint32_t size, uint32_t k, Made* out) {
  broken_ |= k != taking_;
  if (broken_) {
    out->plan.clear();
    out->owed_before.clear();
    out->refusal = "the planner is out of step";
    out->plan_ns = out->wait_ns = 0;
    return;
  }
  ++taking_;
  if (!thread_.joinable()) return make(frame, size, out);
  submit(frame, size, k);  // not given ahead: now
  const uint64_t t0 = now_ns();
  const blocked::Scope mark(blocked::kPlanWait);
  std::unique_lock<std::mutex> lock(mutex_);
  ready_.wait(lock, [this] { return ready_n_ != taken_n_; });
  Made& made = jobs_[taken_n_ % kSlots].made;
  // Swapped, so that neither side allocates again.
  std::swap(*out, made);
  ++taken_n_;
  out->wait_ns = now_ns() - t0;
}

}  // namespace once
