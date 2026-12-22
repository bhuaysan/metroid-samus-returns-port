// Draw-once in the replay (once_run.h).
#include "once_run.h"

#include "profile.h"
#include "targets.h"

namespace once {

void Run::start(const uint8_t* frame, uint32_t size, pica::Gpu* gpu, pica::Renderer* to,
                targets::Targets* targets, const uint8_t* vram, const uint8_t* linear, bool off) {
  to_ = to, targets_ = targets;
  next_ = restore_ = redirect_ = word_ = 0;
  active_ = planned_ = false;
  failure_ = nullptr;
  if (off) {
    plan_.clear();
    settle();  // its failure stays for the next event() or finish()
    return;
  }
  const uint64_t t0 = profile::now_ns();
  content::Memory memory;
  memory.vram = vram;
  memory.linear = linear;
  memory.ctx = targets;
  memory.pending = [](void* ctx, uint32_t addr, uint32_t bytes) {
    return static_cast<targets::Targets*>(ctx)->pending(addr, bytes);
  };
  planner_.plan(frame, size, *gpu, memory, targets->save_refusal() != nullptr, owed_, &plan_);
  ++counts_.frames;
  counts_.refused += planner_.refusal() != nullptr;
  counts_.draws += plan_.draws;
  counts_.ns += profile::now_ns() - t0;
  if (planner_.refusal() != nullptr) {
    settle();
    return;
  }
  planned_ = true;
  if (plan_.empty()) return;  // what is owed stays so, or is overwritten (finish())
  counts_.planned += plan_.skipped != 0;
  active_ = true;
  gpu->set_renderer(this);
}

void Run::restore(const Restore& r, bool swap) {
  bool by_memory = false;
  if (!targets_->mirror(r.depth, r.from, r.to, r.width, r.height, swap, &by_memory)) {
    if (failure_ == nullptr)
      failure_ = targets_->gl_failure() != nullptr ? targets_->gl_failure()
                                                   : "a buffer under draws not flushed";
    return;
  }
  if (by_memory)
    ++counts_.by_memory;
  else if (swap)
    ++counts_.swaps;
  else
    ++counts_.restores;
}

void Run::restores(uint32_t up_to, bool swaps) {
  for (; restore_ < plan_.restores.size() && plan_.restores[restore_].event <= up_to; ++restore_)
    restore(plan_.restores[restore_], plan_.restores[restore_].swap && swaps);
}

bool Run::settle() {
  for (const Owed& o : owed_) restore({0, o.from, o.to, o.width, o.height, o.depth, false}, false);
  owed_.clear();
  return failure_ == nullptr;
}

bool Run::settle(uint32_t addr, uint32_t size) {
  for (const Owed& o : owed_)
    if (addr < o.to + uint64_t(o.width) * o.height * 4 && o.to < uint64_t(addr) + size)
      return settle();
  return true;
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
  if (active_) {
    restores(uint32_t(plan_.skip.size()), complete);
    gpu->set_renderer(to_);
    active_ = false;
    counts_.redirects += plan_.redirects.size();
  }
  if (planned_) {
    owed_ = plan_.owed;
    counts_.owed += owed_.size();
    planned_ = false;
    if (!complete) settle();  // stopped partway: nothing is carried on
  }
  return failure_ == nullptr;
}

}  // namespace once
