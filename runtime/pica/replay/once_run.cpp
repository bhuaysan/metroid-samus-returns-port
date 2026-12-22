// Draw-once in the replay (once_run.h).
#include "once_run.h"

#include "profile.h"
#include "targets.h"

namespace once {

void Run::start(const uint8_t* frame, uint32_t size, pica::Gpu* gpu, pica::Renderer* to,
                targets::Targets* targets, const uint8_t* vram, const uint8_t* linear, bool off) {
  to_ = to, targets_ = targets;
  next_ = restore_ = redirect_ = 0;
  active_ = false;
  failure_ = nullptr;
  if (off) return;
  const uint64_t t0 = profile::now_ns();
  content::Memory memory;
  memory.vram = vram;
  memory.linear = linear;
  memory.ctx = targets;
  memory.pending = [](void* ctx, uint32_t addr, uint32_t bytes) {
    return static_cast<targets::Targets*>(ctx)->pending(addr, bytes);
  };
  planner_.plan(frame, size, *gpu, memory, targets->save_refusal() != nullptr, &plan_);
  ++counts_.frames;
  counts_.refused += planner_.refusal() != nullptr;
  counts_.draws += plan_.draws;
  counts_.ns += profile::now_ns() - t0;
  if (plan_.empty()) return;
  ++counts_.planned;
  active_ = true;
  gpu->set_renderer(this);
}

void Run::restores(uint32_t up_to, bool swaps) {
  for (; restore_ < plan_.restores.size() && plan_.restores[restore_].event <= up_to; ++restore_) {
    const Restore& r = plan_.restores[restore_];
    const bool swap = r.swap && swaps;
    bool by_memory = false;
    if (!targets_->mirror(r.depth, r.from, r.to, r.width, r.height, swap, &by_memory)) {
      if (failure_ == nullptr)
        failure_ = targets_->gl_failure() != nullptr ? targets_->gl_failure()
                                                     : "a buffer under draws not flushed";
      continue;
    }
    if (by_memory)
      ++counts_.by_memory;
    else if (swap)
      ++counts_.swaps;
    else
      ++counts_.restores;
  }
}

bool Run::event() {
  if (!active_) return true;
  restores(next_++);
  return failure_ == nullptr;
}

uint32_t Run::source(uint32_t source) const {
  if (!active_) return source;
  for (const Redirect& r : plan_.redirects)
    if (r.event + 1 == next_) return r.source;
  return source;
}

bool Run::draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t* stop) {
  restores(next_);
  const uint32_t event = next_++;
  if (event < plan_.skip.size() && plan_.skip[event] != 0) {
    ++counts_.skipped;
    if (!targets_->passed_over(gpu) && failure_ == nullptr)
      failure_ = targets_->gl_failure() != nullptr ? targets_->gl_failure()
                                                   : "a buffer could not be set aside";
    return true;
  }
  return to_->draw(gpu, d, stop);
}

bool Run::finish(pica::Gpu* gpu, bool complete) {
  if (!active_) return true;
  restores(uint32_t(plan_.skip.size()), complete);
  gpu->set_renderer(to_);
  active_ = false;
  counts_.redirects += plan_.redirects.size();
  return failure_ == nullptr;
}

}  // namespace once
