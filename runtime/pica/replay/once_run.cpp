// Draw-once in the replay (once_run.h).
#include "once_run.h"

#include <stdio.h>

#include "profile.h"
#include "targets.h"

namespace once {

bool plan_check = false;
bool plan_thread = false;

void Run::check(const uint8_t* frame, uint32_t size, uint32_t k, const pica::Gpu& gpu,
                const uint8_t* vram, const uint8_t* linear, const char* refusal) {
  content::Memory memory;
  memory.vram = vram;
  memory.linear = linear;
  memory.ctx = targets_;
  memory.pending = [](void* ctx, uint32_t addr, uint32_t bytes) {
    return static_cast<targets::Targets*>(ctx)->pending(addr, bytes);
  };
  check_planner_.plan(frame, size, gpu, memory, targets_->save_refusal() != nullptr,
                      made_.owed_before, &check_plan_);
  const Plan &a = check_plan_, &b = plan_;
  const auto skipped = [](const Plan& p) {
    std::vector<uint32_t> at;
    for (uint32_t i = 0; i < p.skip.size(); ++i)
      if (p.skip[i] != 0) at.push_back(i);
    return at;
  };
  const char* what = nullptr;
  if ((check_planner_.refusal() != nullptr) != (refusal != nullptr)) what = "refused";
  if (a.draws != b.draws) what = "draws";
  if (skipped(a) != skipped(b)) what = "draws left out";
  bool same = a.restores.size() == b.restores.size();
  for (size_t i = 0; same && i < a.restores.size(); ++i) {
    const Restore &x = a.restores[i], &y = b.restores[i];
    same = x.event == y.event && x.from == y.from && x.to == y.to && x.width == y.width &&
           x.height == y.height && x.depth == y.depth && x.swap == y.swap;
  }
  if (!same) what = "restores";
  same = a.redirects.size() == b.redirects.size();
  for (size_t i = 0; same && i < a.redirects.size(); ++i)
    same = a.redirects[i].event == b.redirects[i].event &&
           a.redirects[i].source == b.redirects[i].source;
  if (!same) what = "redirects";
  same = a.owed.size() == b.owed.size();
  for (size_t i = 0; same && i < a.owed.size(); ++i) {
    const Owed &x = a.owed[i], &y = b.owed[i];
    same = x.from == y.from && x.to == y.to && x.width == y.width && x.height == y.height &&
           x.depth == y.depth;
  }
  if (!same) what = "owed";
  // The walk of the check may stop early: what it looked at agrees.
  for (size_t i = 0; i < a.one_word.size() && i < b.one_word.size(); ++i)
    if (a.one_word[i] != 2 && a.one_word[i] != b.one_word[i]) what = "a record's one word";
  if (what == nullptr) return;
  ++counts_.differ;
  printf("pica: PLAN frame %u differs: %s (live %s, fed %s)\n", k, what,
         check_planner_.refusal() != nullptr ? check_planner_.refusal() : "planned",
         refusal != nullptr ? refusal : "planned");
}

bool Run::open(const pica::Gpu& gpu, const uint8_t* vram, const uint8_t* linear,
               uint32_t linear_bytes, uint32_t first, bool never) {
  if (ahead_.opened()) return true;
  never_ = never_ || never || !ahead_.open(gpu, vram, linear, linear_bytes, first);
  return !never_;
}

void Run::plan_ahead(const uint8_t* frame, uint32_t size, uint32_t k, uint32_t next,
                     const pica::Gpu& gpu, const uint8_t* vram, const uint8_t* linear,
                     uint32_t linear_bytes, bool never) {
  if (ahead_.threaded() && open(gpu, vram, linear, linear_bytes, next, never))
    ahead_.submit(frame, size, k);
}

void Run::start(const uint8_t* frame, uint32_t size, uint32_t k, pica::Gpu* gpu,
                pica::Renderer* to, targets::Targets* targets, const uint8_t* vram,
                const uint8_t* linear, uint32_t linear_bytes, bool off, bool never) {
  to_ = to, targets_ = targets;
  next_ = restore_ = redirect_ = word_ = 0;
  active_ = planned_ = false;
  failure_ = nullptr;
  if (!open(*gpu, vram, linear, linear_bytes, k, never)) {
    plan_.clear();
    settle();  // its failure stays for the next event() or finish()
    return;
  }
  ahead_.take(frame, size, k, &made_);
  std::swap(plan_, made_.plan);
  const char* refusal = made_.refusal;
  counts_.ns += made_.plan_ns;
  counts_.wait_ns += made_.wait_ns;
  if (plan_check) check(frame, size, k, *gpu, vram, linear, refusal);
  if (off) {
    settle();
    return;
  }
  ++counts_.frames;
  counts_.refused += refusal != nullptr;
  counts_.draws += plan_.draws;
  if (refusal != nullptr) {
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
