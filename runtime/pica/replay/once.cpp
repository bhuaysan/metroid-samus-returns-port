// Draw two buffers of equal content once (once.h).
#include "once.h"

#include <string.h>

#include <algorithm>

#include "../../shared/fill_record.h"
#include "combiner.h"
#include "lighting.h"
#include "texunit.h"
#include "transfer.h"

namespace once {
namespace {

// The capture format's frame record and record types (replay.cpp).
constexpr uint32_t kGx = 1, kList = 2, kMemory = 3;
// VRAM and the linear heap as the records name them and as the registers do (replay.cpp).
constexpr uint32_t kVramBase = 0x1F000000, kLinearBase = 0x30000000, kLinearSize = 0x08000000;
constexpr uint32_t kFcramPhysical = 0x20000000;  // targets.h

uint32_t u32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

bool physical(uint32_t addr, uint32_t size, uint32_t* out) {
  if (addr >= kVramBase && uint64_t(addr) - kVramBase + size <= pica::kVramBytes)
    *out = addr - kVramBase + pica::kVramPhysical;
  else if (addr >= kLinearBase && uint64_t(addr) - kLinearBase + size <= kLinearSize)
    *out = addr - kLinearBase + kFcramPhysical;
  else
    return false;
  return true;
}

bool overlap(uint64_t a, uint64_t a_size, uint64_t b, uint64_t b_size) {
  return a < b + b_size && b < a + a_size;
}

// The registers left out of a draw's number, each with why. Every other register is part of it,
// so that one this list does not know makes numbers differ, never agree. The texture units'
// registers are handled apart (texture_registers()).
struct Excluded {
  uint16_t first, last;
  const char* why;
};
constexpr Excluded kExcluded[] = {
    {0x010, 0x010, "FINALIZE: ends a command list"},
    {0x0E6, 0x0E6, "the fog table's port: the table itself is hashed"},
    {0x0E8, 0x0EF, "the fog table's port: the table itself is hashed"},
    {0x110, 0x111, "FRAMEBUFFER_INVALIDATE and _FLUSH: triggers, no state of a draw"},
    {0x11C, 0x11D, "the targets' addresses: their contents' numbers stand in their place"},
    {0x1C5, 0x1C5, "the lighting tables' port: the tables themselves are hashed"},
    {0x1C8, 0x1CF, "the lighting tables' port: the tables themselves are hashed"},
    // Where the vertices and indices lie: what they hold stands for it (bytes_number()). The
    // arrays' layout stays.
    {0x200, 0x200, "the vertex arrays' base"},
    {0x203, 0x203, "a vertex array's offset"},
    {0x206, 0x206, "a vertex array's offset"},
    {0x209, 0x209, "a vertex array's offset"},
    {0x20C, 0x20C, "a vertex array's offset"},
    {0x20F, 0x20F, "a vertex array's offset"},
    {0x212, 0x212, "a vertex array's offset"},
    {0x215, 0x215, "a vertex array's offset"},
    {0x218, 0x218, "a vertex array's offset"},
    {0x21B, 0x21B, "a vertex array's offset"},
    {0x21E, 0x21E, "a vertex array's offset"},
    {0x221, 0x221, "a vertex array's offset"},
    {0x224, 0x224, "a vertex array's offset"},
    {0x227, 0x227, "the index buffer's offset (its bit 31, 16-bit indices, is required)"},
    {0x22E, 0x22F, "DRAWARRAYS and DRAWELEMENTS: the triggers"},
    {0x231, 0x231, "VTX_FUNC: clears the post-vertex cache, which the port does not keep"},
    {0x232, 0x235, "the fixed attributes' port: the values the draw decodes are hashed"},
    {0x238, 0x23D, "the command buffers' sizes, addresses and jumps"},
    {0x25F, 0x25F, "RESTART_PRIMITIVE: a trigger, required before a strip"},
    {0x2C0, 0x2C8, "the float uniforms' port: the uniforms themselves are hashed"},
    {0x2CB, 0x2D3, "the shader code's port: the program's hash stands for it"},
    {0x2D5, 0x2DD, "the operand descriptors' port: the program's hash stands for them"},
};
// Unit n's registers: BORDER_COLOR to TYPE (texunit.h texunit_reg()), and the address of the
// first image (ADDR1), whose content's number stands in its place.
struct Unit {
  uint16_t first, last, address;
};
constexpr Unit kUnits[3] = {{0x081, 0x08E, 0x085}, {0x091, 0x096, 0x095}, {0x099, 0x09E, 0x09D}};

}  // namespace

uint64_t Planner::bytes_number(uint32_t addr, uint32_t size) {
  const uint64_t n = store_.number(addr, size);
  if (size > kByContent) return n;
  auto found = bytes_.find({addr, size});
  if (found != bytes_.end() && found->second.first == n) return found->second.second;
  scratch_.resize(size);
  const uint64_t h =
      store_.read(addr, size, scratch_.data()) ? content::hash(4, scratch_.data(), size) : n;
  bytes_[{addr, size}] = {n, h};
  return h;
}

int Planner::buffer(uint32_t addr, uint32_t width, uint32_t height, bool depth) {
  for (size_t i = 0; i < buffers_.size(); ++i) {
    const Buffer& b = buffers_[i];
    if (b.addr == addr && b.width == width && b.height == height && b.depth == depth) return int(i);
  }
  Buffer n;
  n.addr = addr, n.width = width, n.height = height, n.depth = depth, n.primary = -1;
  n.owed = false;
  for (size_t i = 0; i < buffers_.size() && n.primary < 0; ++i) {
    const Buffer& b = buffers_[i];
    if (b.primary < 0 && b.width == width && b.height == height && b.depth == depth &&
        !overlap(addr, n.bytes(), b.addr, b.bytes()))
      n.primary = int(i);
  }
  for (const Buffer& b : buffers_)
    if (b.primary >= 0 && overlap(addr, n.bytes(), b.addr, b.bytes()))
      refuse("a buffer over a mirror's bytes");
  n.history.emplace_back(0, store_.number(addr, uint32_t(n.bytes())));
  buffers_.push_back(std::move(n));
  return int(buffers_.size()) - 1;
}

uint64_t Planner::before(const Buffer& b, uint32_t event) const {
  // history's keys are event + 1: the number before `event` is the last entry up to `event`.
  auto it = std::upper_bound(b.history.begin(), b.history.end(), event,
                             [](uint32_t e, const std::pair<uint32_t, uint64_t>& h) {
                               return e < h.first;
                             });
  return it == b.history.begin() ? b.history.front().second : (it - 1)->second;
}

void Planner::touch(uint32_t event, int draw, const std::vector<Range>& reads,
                    const std::vector<Range>& writes, const int target[2], const Range* source) {
  for (size_t i = 0; i < buffers_.size(); ++i) {
    Buffer& b = buffers_[i];
    const uint32_t bytes = uint32_t(b.bytes());
    bool read = false, written = false, all = false;
    for (const Range& r : reads) read |= overlap(r.addr, r.size, b.addr, bytes);
    for (const Range& w : writes) {
      written |= overlap(w.addr, w.size, b.addr, bytes);
      all |= w.addr <= b.addr && uint64_t(w.addr) + w.size >= uint64_t(b.addr) + bytes;
    }
    if (written) {
      const uint64_t n = store_.number(b.addr, bytes);
      if (n != b.history.back().second) b.history.emplace_back(event + 1, n);
    }
    // A record that writes all of a primary and reads nothing (a fill): a restore may hand its
    // GL buffer over just before it.
    if (b.primary < 0) {
      if (all && draw < 0 && reads.empty()) b.overwritten.push_back(event);
      continue;
    }
    if (!read && !written) continue;
    Item it = {};
    it.event = event, it.draw = draw;
    it.writes = draw >= 0 && (target[0] == int(i) || target[1] == int(i));
    it.kill = draw < 0 && all && !read;
    if (source != nullptr && !written && source->addr >= b.addr &&
        uint64_t(source->addr) + source->size <= uint64_t(b.addr) + bytes) {
      // The same bytes of the primary must not be written by this record.
      const Buffer& a = buffers_[size_t(b.primary)];
      const uint32_t at = a.addr + (source->addr - b.addr);
      bool clash = false;
      for (const Range& w : writes) clash |= overlap(w.addr, w.size, at, source->size);
      it.redirectable = !clash;
      it.source = source->addr;
    }
    b.items.push_back(it);
  }
}

void Planner::follow(const pica::Gpu& gpu) {
  follow_ = true;
  gpu_ = gpu;
  gpu_.set_renderer(this);
  pair_ = {};
  dirty_ = false;
}

bool Planner::flush(const pica::Gpu&, uint32_t*) {
  dirty_ = false;
  return true;
}

bool Planner::invalidate(const pica::Gpu&, uint32_t*) {
  if (dirty_) refuse("an INVALIDATE drops draws");
  return true;
}

bool Planner::draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t*) {
  const uint32_t event = events_++;
  Call call = {event, {-1, -1}, false};
  pica::Framebuffer fb;
  if (pica::framebuffer(gpu, &fb) != pica::kNumRegs) {
    refuse("a framebuffer that does not decode");
    return true;
  }
  if (refusal_ != nullptr && !follow_) return true;
  if (dirty_ && (fb.colour_addr != pair_.colour_addr || fb.depth_addr != pair_.depth_addr ||
                 fb.width != pair_.width || fb.height != pair_.height))
    refuse("buffers left without a FLUSH");
  pair_ = fb;
  dirty_ |= fb.colour_write || fb.depth_write || fb.stencil_write;
  const uint32_t bytes = fb.width * fb.height * 4;
  if (fb.colour_write) wrote(fb.colour_addr, bytes);
  if (fb.depth_write || fb.stencil_write) wrote(fb.depth_addr, bytes);
  if (refusal_ != nullptr) return true;
  if (overlap(fb.colour_addr, bytes, fb.depth_addr, bytes)) refuse("colour over depth");
  const bool colour = d.colour_write[0] || d.colour_write[1] || d.colour_write[2] || d.colour_write[3];
  const bool depth = d.depth_write;

  // What the draw reads besides its targets, and the number of all that decides its result.
  // A draw whose reads cannot be told ends the plan: it may read a mirror.
  reads_.clear();
  bool feedback = false;
  pica::Combiner c;
  uint32_t units = 0;
  if (pica::combiner_config(gpu, &c) == pica::kNumRegs)
    units = c.sources >> pica::kSrcTexture0 & 7;
  else
    refuse("a draw whose combiner does not decode");
  uint32_t regs[pica::kNumRegs];
  memcpy(regs, gpu.regs(), sizeof regs);
  for (const Excluded& e : kExcluded)
    memset(regs + e.first, 0, 4u * (e.last - e.first + 1));
  for (uint32_t n = 0; n < 3; ++n) {
    if (units >> n & 1)
      regs[kUnits[n].address] = 0;
    else  // a unit no stage reads changes no pixel
      memset(regs + kUnits[n].first, 0, 4u * (kUnits[n].last - kUnits[n].first + 1));
  }
  uint64_t key = content::hash(1, regs, sizeof regs);
  key = content::mix(key, gpu.vsh_program_hash());
  key = content::hash(key, gpu.vsh_floats(), pica::kFloatUniforms * 4 * sizeof(float));
  for (uint32_t i = 0; i < d.attributes; ++i)
    if (d.attr[i].fixed) key = content::hash(key ^ i, d.attr[i].value, sizeof d.attr[i].value);
  key = content::hash(key, gpu.fog_table(), pica::kFogEntries * 4);
  if (pica::lighting_on(gpu)) {
    // 24 KiB that seldom change.
    if (!light_hashed_ || light_changes_ != gpu.lighting_changes()) {
      light_hash_ = content::hash(2, gpu.lighting_table(0),
                                  size_t(pica::kLightTables) * pica::kLightEntries * 4);
      light_changes_ = gpu.lighting_changes();
      light_hashed_ = true;
    }
    key = content::mix(key, light_hash_);
  }
  for (uint32_t n = 0; n < 3; ++n) {
    if (!(units >> n & 1)) continue;
    pica::TexUnit t;
    if (pica::texunit_config(gpu, n, &t) != pica::kNumRegs) {
      refuse("a draw whose texture unit does not decode");
      continue;
    }
    // A texture over a buffer the draw writes: its texels change under the draw.
    if ((colour && overlap(t.addr, t.bytes, fb.colour_addr, bytes)) ||
        (depth && overlap(t.addr, t.bytes, fb.depth_addr, bytes)))
      feedback = true;
    reads_.push_back({t.addr, t.bytes});
    key = content::mix(key ^ n, store_.number(t.addr, t.bytes));
  }
  // The indices and the vertex arrays as far as they reach (pipeline.cpp, draw()).
  const uint32_t index_bytes = d.count * 2;
  const uint64_t index_n = store_.number(d.index_addr, index_bytes);
  Indices& seen = indices_[(d.index_addr >> 1 ^ d.count) % 64];
  bool indexed = seen.count == d.count && seen.addr == d.index_addr && seen.n == index_n;
  if (!indexed) {
    scratch_.resize(index_bytes);
    if (store_.read(d.index_addr, index_bytes, scratch_.data())) {
      const uint16_t* x = reinterpret_cast<const uint16_t*>(scratch_.data());
      uint16_t lo = 0xFFFF, hi = 0;
      for (uint32_t i = 0; i < d.count; ++i) lo = std::min(lo, x[i]), hi = std::max(hi, x[i]);
      // A number by address says nothing of another frame's bytes: the cache is the frame's.
      seen = {d.index_addr, d.count, index_n, lo, hi};
      indexed = true;
    }
  }
  if (indexed) {
    const uint32_t lo = seen.lo, hi = seen.hi;
    reads_.push_back({d.index_addr, d.count * 2});
    key = content::mix(key, bytes_number(d.index_addr, index_bytes));
    for (uint32_t b = 0; b < 12; ++b) {
      if (!d.buffer[b].used) continue;
      const uint64_t first = uint64_t(d.buffer[b].addr) + uint64_t(lo) * d.buffer[b].stride;
      const uint64_t size = uint64_t(hi - lo + 1) * d.buffer[b].stride;
      if (first + size > 0xFFFFFFFFu) {
        refuse("vertices outside memory");
        continue;
      }
      reads_.push_back({uint32_t(first), uint32_t(size)});
      key = content::mix(key ^ b, bytes_number(uint32_t(first), uint32_t(size)));
    }
  } else {
    refuse("indices the GPU made");
  }
  if (dirty_)
    for (const Range& r : reads_)
      if (overlap(r.addr, r.size, fb.colour_addr, bytes) || overlap(r.addr, r.size, fb.depth_addr, bytes))
        refuse("a draw reads its buffers before a FLUSH");
  if (feedback) key = store_.unique();

  if (colour) call.target[0] = buffer(fb.colour_addr, fb.width, fb.height, false);
  if (depth) call.target[1] = buffer(fb.depth_addr, fb.width, fb.height, true);
  // A draw changes part of its targets: each's new number comes from its old one.
  const uint64_t colour_in = colour ? store_.number(fb.colour_addr, bytes) : 0;
  const uint64_t depth_in = d.depth_test || depth ? store_.number(fb.depth_addr, bytes) : 0;
  writes_.clear();
  if (colour) {
    store_.write(fb.colour_addr, bytes,
                 content::mix(content::mix(key, colour_in), d.depth_test ? depth_in : 0));
    writes_.push_back({fb.colour_addr, bytes});
    reads_.push_back({fb.colour_addr, bytes});
  }
  if (depth) {
    store_.write(fb.depth_addr, bytes, content::mix(content::mix(key, depth_in), 2));
    writes_.push_back({fb.depth_addr, bytes});
  }
  if (d.depth_test || depth) reads_.push_back({fb.depth_addr, bytes});
  touch(event, int(calls_.size()), reads_, writes_, call.target, nullptr);
  calls_.push_back(call);
  return true;
}

void Planner::memory(const uint8_t* r) {
  const uint32_t event = events_++;
  const uint32_t size = u32(r + 12);
  // One answer a record, so that they stay in the records' order: 2, not looked at.
  one_word_->push_back(2);
  uint32_t addr;
  if (!physical(u32(r + 8), size, &addr)) return refuse("memory outside VRAM and the linear heap");
  const bool fill = u32(r) == fill_record::kType;
  wrote(addr, size, r + 16, fill);
  if (dirty_) {
    const uint32_t bytes = pair_.width * pair_.height * 4;
    if (overlap(addr, size, pair_.colour_addr, bytes) || overlap(addr, size, pair_.depth_addr, bytes))
      refuse("memory written under draws not flushed");
  }
  if (refusal_ != nullptr && !follow_) return;
  if (fill) {
    store_.write_word(addr, size, u32(r + 16));
    one_word_->back() = 1;
  } else {
    one_word_->back() = store_.write_bytes(addr, size, r + 16);
  }
  if (refusal_ != nullptr) return;
  reads_.clear();
  writes_.assign(1, {addr, size});
  const int none[2] = {-1, -1};
  touch(event, -1, reads_, writes_, none, nullptr);
}

void Planner::gx(const uint8_t* r) {
  const uint32_t event = events_++;
  uint32_t w[8];
  memcpy(w, r + 8, sizeof w);
  const uint32_t command = w[0] & 0xFF;
  if (command != 3 && command != 4) return;  // fills and DMAs arrive as MEMORY records
  reads_.clear();
  writes_.clear();
  uint32_t src, dst, in_bytes, out_bytes;
  if (command == 3) {
    const pica::Transfer t = {w[3] & 0xFFFF, w[3] >> 16, w[4] & 0xFFFF, w[4] >> 16, w[5]};
    if (!pica::transfer_sizes(t, &in_bytes, &out_bytes) || !physical(w[1], in_bytes, &src) ||
        !physical(w[2], out_bytes, &dst) || overlap(src, in_bytes, dst, out_bytes))
      return refuse("a transfer the replay stops at");
    wrote(dst, out_bytes);
    store_.write(dst, out_bytes,
                 content::mix(content::hash(3, &t, sizeof t), store_.number(src, in_bytes)));
    writes_.push_back({dst, out_bytes});
  } else {
    const pica::TextureCopy c = {w[3], w[4], w[5], w[6]};
    if (!pica::texture_copy_sizes(c, &in_bytes, &out_bytes) || !physical(w[1], in_bytes, &src) ||
        !physical(w[2], out_bytes, &dst) || overlap(src, in_bytes, dst, out_bytes))
      return refuse("a copy the replay stops at");
    // The bytes move as texture_copy() moves them (transfer.cpp).
    const bool gaps = (c.flags & 4) != 0;
    const uint32_t in_w = gaps ? (c.in_dim & 0xFFFF) * 16 : c.size, in_gap = gaps ? (c.in_dim >> 16) * 16 : 0;
    const uint32_t out_w = gaps ? (c.out_dim & 0xFFFF) * 16 : c.size, out_gap = gaps ? (c.out_dim >> 16) * 16 : 0;
    uint32_t ip = 0, op = 0, in_left = in_w, out_left = out_w;
    for (uint32_t done = 0; done < c.size;) {
      uint32_t n = c.size - done;
      if (n > in_left) n = in_left;
      if (n > out_left) n = out_left;
      wrote(dst + op, n);
      store_.copy(dst + op, src + ip, n);
      writes_.push_back({dst + op, n});
      done += n, ip += n, op += n, in_left -= n, out_left -= n;
      if (in_left == 0) ip += in_gap, in_left = in_w;
      if (out_left == 0) op += out_gap, out_left = out_w;
    }
  }
  reads_.push_back({src, in_bytes});
  if (dirty_) {
    const uint32_t bytes = pair_.width * pair_.height * 4;
    for (const Range& range : {Range{src, in_bytes}, Range{dst, out_bytes}})
      if (overlap(range.addr, range.size, pair_.colour_addr, bytes) ||
          overlap(range.addr, range.size, pair_.depth_addr, bytes))
        return refuse("a copy of draws not flushed");
  }
  if (refusal_ != nullptr) return;
  const int none[2] = {-1, -1};
  const Range source = {src, in_bytes};
  touch(event, -1, reads_, writes_, none, &source);
}

bool Planner::moment(const Buffer& from, uint64_t n, uint32_t lo, uint32_t hi, uint32_t* at,
                     bool* swap) const {
  for (uint32_t f : from.overwritten)
    if (f >= lo && f <= hi && before(from, f) == n) {
      *at = f, *swap = true;
      return true;
    }
  *swap = false;
  if (before(from, lo) == n) {
    *at = lo;
    return true;
  }
  for (const auto& h : from.history)
    if (h.first > lo && h.first <= hi && h.second == n) {
      *at = h.first;
      return true;
    }
  return false;
}

void Planner::decide(Plan* plan) {
  for (Call& c : calls_) {
    c.skip = c.target[0] >= 0 || c.target[1] >= 0;
    for (int t : c.target)
      if (t >= 0 && buffers_[size_t(t)].primary < 0) c.skip = false;
  }
  // A run of a mirror's skipped draws, ended by whatever else touches the mirror (or the frame's
  // end), needs the primary to have the mirror's content at some moment between: else its draws
  // are made after all, which may end another run, and so on until nothing changes.
  std::vector<size_t> run;
  const Item end = {events_, 0, -1, false, false, false};
  for (bool changed = true; changed;) {
    changed = false;
    for (const Buffer& b : buffers_) {
      if (b.primary < 0) continue;
      const Buffer& a = buffers_[size_t(b.primary)];
      run.clear();
      for (size_t k = 0; k <= b.items.size(); ++k) {
        const Item& it = k < b.items.size() ? b.items[k] : end;
        if (it.draw >= 0 && calls_[size_t(it.draw)].skip) {
          if (it.writes) run.push_back(size_t(it.draw));
          continue;
        }
        if (run.empty()) continue;
        uint32_t at;
        bool swap;
        if (!moment(a, before(b, it.event), calls_[run.back()].event + 1, it.event, &at, &swap)) {
          for (size_t c : run) calls_[c].skip = false;
          changed = true;
        }
        run.clear();
      }
    }
  }
  plan->skip.assign(events_, 0);
  plan->draws = uint32_t(calls_.size());
  for (const Call& c : calls_)
    if (c.skip) plan->skip[c.event] = 1, ++plan->skipped;
  for (const Buffer& b : buffers_) {
    if (b.primary < 0) continue;
    const Buffer& a = buffers_[size_t(b.primary)];
    bool stale = b.owed;
    uint32_t lo = 0;
    for (size_t k = 0; k <= b.items.size(); ++k) {
      const Item& it = k < b.items.size() ? b.items[k] : end;
      if (it.draw >= 0 && calls_[size_t(it.draw)].skip) {
        if (it.writes) stale = true, lo = it.event + 1;
        continue;
      }
      if (!stale) continue;
      const uint64_t n = before(b, it.event);
      // Still the primary's content at the frame's end: it stays owed, and the next frame's fill
      // usually makes it nothing.
      if (k == b.items.size() && before(a, it.event) == n) {
        plan->owed.push_back({a.addr, b.addr, b.width, b.height, b.depth});
        continue;
      }
      if (it.redirectable && before(a, it.event) == n) {
        // The mirror stays stale: nothing of it changes, so a later restore may still take any
        // moment since its last draw, before this record included.
        plan->redirects.push_back({it.event, a.addr + (it.source - b.addr)});
        continue;
      }
      stale = false;
      if (it.kill) continue;
      Restore r = {0, a.addr, b.addr, b.width, b.height, b.depth, false};
      if (!moment(a, n, lo, it.event, &r.event, &r.swap)) {  // decide()'s own mistake
        refuse("no moment to restore a mirror");
        plan->clear();
        return;
      }
      plan->restores.push_back(r);
    }
  }
  const auto by_event = [](const auto& x, const auto& y) { return x.event < y.event; };
  std::stable_sort(plan->restores.begin(), plan->restores.end(), by_event);
  std::stable_sort(plan->redirects.begin(), plan->redirects.end(), by_event);
  // Two mirrors restored from one primary at one event: only the last takes its GL buffer.
  for (size_t i = 0; i < plan->restores.size(); ++i)
    for (size_t j = i + 1; j < plan->restores.size(); ++j)
      if (plan->restores[i].event == plan->restores[j].event &&
          plan->restores[i].from == plan->restores[j].from)
        plan->restores[i].swap = false;
}

void Planner::plan(const uint8_t* frame, uint32_t size, const pica::Gpu& gpu,
                   const content::Memory& memory_view, bool dirty, const std::vector<Owed>& owed,
                   Plan* plan) {
  plan->clear();
  refusal_ = nullptr;
  if (dirty) return refuse("draws not flushed from the frames before");
  // Without a command list there is no draw to leave out, and nothing to walk.
  bool lists = false;
  for (uint32_t p = 16; p < size && !lists; p += u32(frame + p + 4)) lists = u32(frame + p) == kList;
  if (!lists && owed.empty()) return;
  gpu_ = gpu;
  gpu_.set_renderer(this);
  pair_ = {};
  dirty_ = false;
  walk(frame, size, memory_view, owed, plan);
}

void Planner::plan(const uint8_t* frame, uint32_t size, const content::Memory& memory_view,
                   const std::vector<Owed>& owed, Plan* plan) {
  plan->clear();
  refusal_ = nullptr;
  if (dirty_) refuse("draws not flushed from the frames before");
  walk(frame, size, memory_view, owed, plan);
}

void Planner::walk(const uint8_t* frame, uint32_t size, const content::Memory& memory_view,
                   const std::vector<Owed>& owed, Plan* plan) {
  one_word_ = &plan->one_word;
  written_.clear();
  store_.reset(memory_view);
  buffers_.clear();
  calls_.clear();
  events_ = 0;
  memset(indices_, 0, sizeof indices_);
  bytes_.clear();
  for (const Owed& o : owed) {
    const uint32_t bytes = o.width * o.height * 4;
    const uint64_t n = store_.number(o.from, bytes);
    store_.write(o.from, bytes, n);
    store_.write(o.to, bytes, n);
    const int a = buffer(o.from, o.width, o.height, o.depth);
    Buffer& b = buffers_[size_t(buffer(o.to, o.width, o.height, o.depth))];
    b.primary = a;
    b.owed = true;
  }
  // A planner that follows walks on after giving up: the processor and writes() stay right.
  for (uint32_t p = 16; p < size && (follow_ || refusal_ == nullptr); p += u32(frame + p + 4)) {
    const uint8_t* r = frame + p;
    const uint32_t type = u32(r);
    if (type == kGx) {
      gx(r);
    } else if (type == kMemory || type == fill_record::kType) {
      memory(r);
    } else if (type == kList) {
      if (gpu_.submit_list(reinterpret_cast<const uint32_t*>(r + 16), u32(r + 12) / 4).stop !=
          pica::Stop::kNone)
        refuse("the processor stops");
    }
  }
  if (dirty_) refuse("draws not flushed at the frame's end");
  if (refusal_ == nullptr) decide(plan);
}

}  // namespace once
