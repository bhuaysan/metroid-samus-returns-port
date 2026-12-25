// Draw two buffers of equal content once (#262). Before a frame is replayed, its records are
// walked once with a processor of their own and a renderer that draws nothing, which gives every
// buffer's content a number (content.h): equal numbers, equal bytes. A second buffer of one
// size (the mirror) that goes through the numbers a first one (its primary) has is not drawn:
// the plan says which draws to leave out, which copies to take from the primary instead, and
// where the mirror is given the primary's bytes by one copy in GL. What cannot be proven equal is
// drawn. No GL here, and nothing shared with the replay but what plan() is given.
//
// Events: the frame's GX and MEMORY records and its draws (Renderer::draw calls), counted from 0
// in the order the replay meets them. The plan names events.
#pragma once

#include <stdint.h>

#include <map>
#include <utility>
#include <vector>

#include "content.h"
#include "pica.h"

namespace once {

// Before event `event` (the count of events: after the last record), `to` takes the content of
// `from`, two buffers of `width` x `height` pixels, colour (RGBA8) or depth and stencil. With
// `swap`, the event writes all of `from`, so that its GL buffer can be handed over without a copy.
struct Restore {
  uint32_t event, from, to, width, height;
  bool depth, swap;
};
// GX record `event` (a TextureCopy or DisplayTransfer) reads at physical `source` instead.
struct Redirect {
  uint32_t event, source;
};

// A mirror left stale past a frame's end: `to` holds `from`'s content, neither memory nor GL has
// it there yet. Carried into the next frame's plan; restored before anything outside a plan could
// see `to` or change `from`.
struct Owed {
  uint32_t from, to, width, height;
  bool depth;
};

struct Plan {
  std::vector<uint8_t> skip;        // by event: a draw that is not made
  std::vector<Restore> restores;    // by event, ascending
  std::vector<Redirect> redirects;  // by event, ascending
  std::vector<Owed> owed;           // left stale at the frame's end
  // By MEMORY record, in order, as far as the planner walked: its bytes are one 32-bit word
  // repeated. The replay then need not look again (Targets::sync).
  std::vector<uint8_t> one_word;
  uint32_t draws = 0, skipped = 0;
  // Nothing of the frame differs from drawing everything.
  bool empty() const { return skipped == 0 && restores.empty() && redirects.empty(); }
  void clear() {
    skip.clear(), restores.clear(), redirects.clear(), owed.clear(), one_word.clear();
    draws = skipped = 0;
  }
};

class Planner final : public pica::Renderer {
 public:
  // What a followed walk wrote, in order: a MEMORY record's bytes, or (nullptr) the GPU's.
  // Physical addresses.
  struct Write {
    uint32_t addr, size;
    const uint8_t* bytes;
    bool fill;  // bytes points at just one word
  };
  // From now on the planner keeps the processor and the draws not flushed across plan() calls,
  // starting at `gpu`: each call gets the next record and walks all of it, also a frame it
  // gives up on, and writes() says what the walk wrote.
  void follow(const pica::Gpu& gpu);
  const std::vector<Write>& writes() const { return written_; }
  // As plan() below, for a planner that follows.
  void plan(const uint8_t* frame, uint32_t size, const content::Memory& memory,
            const std::vector<Owed>& owed, Plan* plan);
  // The frame record at `frame` (`size` bytes, checked by the caller), replayed by a processor in
  // the state of `gpu` over memory as `memory` has it now. `dirty`: GL holds draws of the frames
  // before that no FLUSH has followed. `owed`: the mirrors the plans before left stale; when this
  // one gives up (refusal()), the caller restores them first. `plan` is left empty (every draw drawn) when nothing is
  // proven equal or the frame holds what is not handled.
  void plan(const uint8_t* frame, uint32_t size, const pica::Gpu& gpu,
            const content::Memory& memory, bool dirty, const std::vector<Owed>& owed, Plan* plan);
  // Why the last plan() gave up on the whole frame, or nullptr.
  const char* refusal() const { return refusal_; }

  // The processor's renderer while plan() walks; not for callers.
  bool flush(const pica::Gpu& gpu, uint32_t* stop) override;
  bool invalidate(const pica::Gpu& gpu, uint32_t* stop) override;
  bool draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t* stop) override;
  bool left_out(const pica::Gpu&, uint32_t) override { return true; }

 private:
  // What one event does to one buffer.
  struct Item {
    uint32_t event;
    uint32_t source;  // kRedirectable: the address the event reads at, inside the buffer
    int draw;         // the draw's index in draws_, -1 a record
    bool writes;      // a draw that writes this buffer as its target
    bool redirectable, kill;
  };
  struct Buffer {
    uint32_t addr, width, height;
    bool depth;
    int primary;  // -1: a primary itself
    bool owed;    // stale at the frame's start
    uint64_t bytes() const { return uint64_t(width) * height * 4; }
    std::vector<std::pair<uint32_t, uint64_t>> history;  // (event, number after it)
    std::vector<Item> items;                             // a mirror's, by event
    std::vector<uint32_t> overwritten;                   // records that write all of it
  };
  struct Call {
    uint32_t event;
    int target[2];  // the buffers it writes (colour, depth), -1 none
    bool skip;
  };
  struct Range {
    uint32_t addr, size;
  };
  void refuse(const char* why) {
    if (refusal_ == nullptr) refusal_ = why;
  }
  // The number of vertex or index data for a draw's number. Up to kByContent bytes it is the
  // bytes' hash, so that the same data in two places is the same: the game writes some quads once
  // for each eye. Larger ranges keep the store's number.
  static constexpr uint32_t kByContent = 16u << 10;
  uint64_t bytes_number(uint32_t addr, uint32_t size);
  int buffer(uint32_t addr, uint32_t width, uint32_t height, bool depth);
  // The event that reads `reads` and writes `writes`: the mirrors' items, and every buffer's
  // number after it where it changed. `source`: the one range a TextureCopy or DisplayTransfer
  // reads, or nullptr.
  void touch(uint32_t event, int draw, const std::vector<Range>& reads,
             const std::vector<Range>& writes, const int target[2], const Range* source);
  void gx(const uint8_t* record);
  void memory(const uint8_t* record);
  uint64_t before(const Buffer& b, uint32_t event) const;
  // The event in [lo, hi] before which `from` has content `n`, for a restore; false when none.
  // *swap: that event writes all of `from`.
  bool moment(const Buffer& from, uint64_t n, uint32_t lo, uint32_t hi, uint32_t* at,
              bool* swap) const;
  void decide(Plan* plan);

  void walk(const uint8_t* frame, uint32_t size, const content::Memory& memory,
            const std::vector<Owed>& owed, Plan* plan);
  void wrote(uint32_t addr, uint32_t size, const uint8_t* bytes = nullptr, bool fill = false) {
    if (follow_) written_.push_back({addr, size, bytes, fill});
  }

  bool follow_ = false;
  std::vector<Write> written_;
  pica::Gpu gpu_;
  content::Store store_;
  std::vector<Buffer> buffers_;
  std::vector<Call> calls_;
  std::vector<Range> reads_, writes_;
  std::vector<uint8_t> scratch_;
  // bytes_number() of the frame by range: (store number, result).
  std::map<std::pair<uint32_t, uint32_t>, std::pair<uint64_t, uint64_t>> bytes_;
  // The least and greatest index of index ranges read before, by place, count and content: both
  // eyes, and many draws, use the same ones.
  struct Indices {
    uint32_t addr, count;
    uint64_t n;
    uint32_t lo, hi;
  };
  Indices indices_[64] = {};
  // The lighting tables' hash, made again only when they change (Gpu::lighting_changes()).
  uint64_t light_hash_ = 0;
  uint32_t light_changes_ = 0;
  bool light_hashed_ = false;
  uint32_t events_ = 0;
  std::vector<uint8_t>* one_word_ = nullptr;  // the plan's
  // The pair of the last draw, and whether a draw into it has not been flushed yet: the replay
  // stops at a switch away from it, and at reads of it.
  pica::Framebuffer pair_ = {};
  bool dirty_ = false;
  const char* refusal_ = nullptr;
};

}  // namespace once
