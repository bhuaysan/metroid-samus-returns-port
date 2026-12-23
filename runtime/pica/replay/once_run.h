// Draw-once (#262) in the replay: the frame's plan (once.h) carried out in GL. One per replay.
//
// Each frame: start() before its records, event() before each GX and MEMORY record (the draws
// are events too, counted in draw()), source() for that record's source, finish() after the last
// record and the held draws. While a frame's plan leaves draws out, this stands between the
// processor and the pipeline as its renderer.
#pragma once

#include <stdint.h>

#include <vector>

#include "once.h"
#include "once_ahead.h"
#include "once_counts.h"
#include "pica.h"

namespace targets {
class Targets;
}

namespace once {

// The check of the plans: each frame is also planned from the replay's own processor and memory
// as they stand before it, and a plan that differs from the feed's is counted and named
// (Counts::differ).
extern bool plan_check;
// pica-replay plans ahead on a thread (PICA_REPLAY_AHEAD=1).
extern bool plan_thread;

class Run final : public pica::Renderer {
 public:
  // The plans are made on a thread of their own from now on; before the first record.
  void thread() { ahead_.start(); }
  // Ahead::cpus().
  void thread_cpus(uint32_t cpus) { ahead_.cpus(cpus); }
  // Record `k`, checked, before it is replayed (`next`: the record the replay takes next): with
  // thread(), its plan is made meanwhile. The
  // bytes must stay as they are until the frame has been replayed or the Run is gone. `gpu`,
  // `vram`, `linear` and `never` as start()'s, read at the first record only.
  void plan_ahead(const uint8_t* frame, uint32_t size, uint32_t k, uint32_t next, const pica::Gpu& gpu,
                  const uint8_t* vram, const uint8_t* linear, uint32_t linear_bytes, bool never);
  // `off`: every draw of this frame is drawn (the switch, or a case the caller does not plan
  // for). `never`: the switch as the session began; with it set at the first record, the
  // session plans nothing. The plans are made from the records (once_feed.h), so every record
  // is given to them, off or not.
  void start(const uint8_t* frame, uint32_t size, uint32_t k, pica::Gpu* gpu, pica::Renderer* to,
             targets::Targets* targets, const uint8_t* vram, const uint8_t* linear,
             uint32_t linear_bytes, bool off, bool never);
  // False when a buffer could not be restored (failure()).
  bool event();
  // For the next MEMORY record, in the frame's order: 1 its bytes are one 32-bit word repeated,
  // 0 they are not, -1 the plan does not say.
  int one_word() {
    if (word_ >= plan_.one_word.size()) return -1;
    const uint8_t v = plan_.one_word[word_++];
    return v > 1 ? -1 : v;
  }
  // The physical source the record of the last event() reads at, given `source`.
  uint32_t source(uint32_t source) const;
  // Restores what the frame's end asks and gives `gpu` its renderer back; false as event().
  // `complete` false (the frame stopped partway): copies only, since the records a handed-over
  // buffer counts on may not have run.
  bool finish(pica::Gpu* gpu, bool complete);
  // Restores what the frames so far left owed: before the replay reads all of memory, or saves
  // its state. False as event().
  bool settle();
  // The same when [addr, addr + size) reaches a buffer that is owed.
  bool settle(uint32_t addr, uint32_t size);
  const char* failure() const { return failure_; }
  const Counts& counts() const { return counts_; }

  bool flush(const pica::Gpu& gpu, uint32_t* stop) override { return to_->flush(gpu, stop); }
  bool invalidate(const pica::Gpu& gpu, uint32_t* stop) override {
    return to_->invalidate(gpu, stop);
  }
  bool draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t* stop) override;
  bool left_out(const pica::Gpu& gpu, uint32_t stop) override { return to_->left_out(gpu, stop); }

 private:
  void restores(uint32_t up_to, bool swaps = true);
  void restore(const Restore& r, bool swap);

  void check(const uint8_t* frame, uint32_t size, uint32_t k, const pica::Gpu& gpu,
             const uint8_t* vram, const uint8_t* linear, const char* refusal);

  // Opens the feed at the session's first record; false when the session plans nothing.
  bool open(const pica::Gpu& gpu, const uint8_t* vram, const uint8_t* linear,
            uint32_t linear_bytes, uint32_t first, bool never);

  Ahead ahead_;
  Planner check_planner_;
  Made made_;
  Plan plan_, check_plan_;
  bool never_ = false;
  pica::Renderer* to_ = nullptr;
  targets::Targets* targets_ = nullptr;
  uint32_t next_ = 0, restore_ = 0, redirect_ = 0, word_ = 0;
  bool active_ = false, planned_ = false;
  std::vector<Owed> owed_;  // across frames
  const char* failure_ = nullptr;
  Counts counts_;
};

}  // namespace once
