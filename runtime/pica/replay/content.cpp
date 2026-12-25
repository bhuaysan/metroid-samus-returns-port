// The content numbers of the replay's memory (content.h).
#include "content.h"

#include <string.h>

#include <vector>

#include "pica.h"

namespace content {
namespace {

constexpr uint64_t kA = 0x2D358DCCAA6C78A5u, kB = 0x8BB84B93962EACC9u, kC = 0x4B33A62ED433D4A3u;
// Seeds, so that numbers made different ways do not meet.
constexpr uint64_t kAddress = 1, kWordSeed = 2, kComposite = 3, kUnique = 4, kContent = 5;
constexpr uint32_t kFcramPhysical = 0x20000000, kFcramBytes = 0x08000000;  // targets.h

// Every byte of [p, p + size) repeats its first four.
bool uniform(const uint8_t* p, uint32_t size) {
  return size >= 4 && size % 4 == 0 && memcmp(p, p + 4, size - 4) == 0;
}

}  // namespace

uint64_t mix(uint64_t a, uint64_t b) {
  __extension__ typedef unsigned __int128 u128;
  const u128 m = u128(a ^ kA) * (b ^ kB);
  return uint64_t(m) ^ uint64_t(m >> 64);
}

uint64_t hash(uint64_t seed, const void* data, size_t size) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  uint64_t h = mix(seed, size ^ kC);
  // Large ranges in four lanes that do not wait for each other.
  if (size >= 128) {
    uint64_t lane[4] = {h, h ^ kA, h ^ kB, h ^ kC};
    for (; size >= 64; p += 64, size -= 64) {
      uint64_t w[8];
      memcpy(w, p, 64);
      for (int i = 0; i < 4; ++i) lane[i] = mix(w[2 * i] ^ lane[i], w[2 * i + 1]);
    }
    h = mix(mix(lane[0], lane[1]), mix(lane[2] ^ kA, lane[3]));
  }
  for (; size >= 16; p += 16, size -= 16) {
    uint64_t w[2];
    memcpy(w, p, 16);
    h = mix(w[0] ^ h, w[1]);
  }
  if (size != 0) {
    uint64_t w[2] = {0, 0};
    memcpy(w, p, size);
    h = mix(w[0] ^ h, w[1]);
  }
  return h;
}

void Store::reset(const Memory& memory) {
  memory_ = memory;
  pieces_.clear();
  gaps_.clear();
  unique_ = 0;
}

uint64_t Store::unique() { return mix(kUnique, ++unique_); }

const uint8_t* Store::at(uint32_t addr, uint32_t size) const {
  if (addr >= pica::kVramPhysical && uint64_t(addr) - pica::kVramPhysical + size <= pica::kVramBytes)
    return memory_.vram == nullptr ? nullptr : memory_.vram + (addr - pica::kVramPhysical);
  if (addr >= kFcramPhysical && uint64_t(addr) - kFcramPhysical + size <= kFcramBytes)
    return memory_.linear == nullptr ? nullptr : memory_.linear + (addr - kFcramPhysical);
  return nullptr;
}

void Store::advance(Piece& p, uint32_t by) {
  if (p.kind == kNumber) p.off += by;
  if (p.kind == kBytes) p.off += by, p.bytes += by;
}

void Store::cut(uint32_t addr, uint32_t end) {
  auto it = pieces_.lower_bound(addr);
  if (it != pieces_.begin()) {
    auto before = it;
    --before;
    if (before->second.end > addr) {
      if (before->second.end > end) {  // the range lies inside: keep what follows it
        Piece tail = before->second;
        advance(tail, end - before->first);
        pieces_.emplace(end, tail);
      }
      before->second.end = addr;
    }
  }
  while (it != pieces_.end() && it->first < end) {
    if (it->second.end > end) {
      Piece tail = it->second;
      advance(tail, end - it->first);
      pieces_.erase(it);
      pieces_.emplace(end, tail);
      break;
    }
    it = pieces_.erase(it);
  }
}

void Store::write(uint32_t addr, uint32_t size, uint64_t n) {
  if (size == 0) return;
  cut(addr, addr + size);
  Piece p;
  p.end = addr + size, p.kind = kNumber, p.n = n, p.len = size;
  pieces_.emplace(addr, p);
}

template <class F>
bool Store::visit(uint32_t addr, uint32_t size, F f) const {
  const uint32_t end = addr + size;
  auto it = pieces_.upper_bound(addr);
  if (it != pieces_.begin()) {
    auto before = it;
    --before;
    if (before->second.end > addr) it = before;
  }
  uint32_t done = addr;
  const auto memory = [&](uint32_t to) {
    const uint8_t* m = at(done, to - done);
    if (m == nullptr || (memory_.pending != nullptr && memory_.pending(memory_.ctx, done, to - done)))
      return false;
    if (!f(done, to - done, m, 0u)) return false;
    done = to;
    return true;
  };
  for (; it != pieces_.end() && it->first < end; ++it) {
    if (it->first > done && !memory(it->first)) return false;
    const Piece& p = it->second;
    const uint32_t stop = p.end < end ? p.end : end;
    if (p.kind == kNumber) return false;
    if (!f(done, stop - done, p.kind == kBytes ? p.bytes + (done - it->first) : nullptr,
           uint32_t(p.n)))
      return false;
    done = stop;
  }
  return done >= end || memory(end);
}

bool Store::same(uint32_t addr, uint32_t size, const uint8_t* bytes) const {
  return visit(addr, size, [&](uint32_t from, uint32_t length, const uint8_t* now, uint32_t word) {
    if (now != nullptr) return memcmp(now, bytes + (from - addr), length) == 0;
    for (uint32_t a = from; a < from + length; ++a)
      if (bytes[a - addr] != uint8_t(word >> (8 * (a % 4)))) return false;
    return true;
  });
}

bool Store::read(uint32_t addr, uint32_t size, uint8_t* out) const {
  return visit(addr, size, [&](uint32_t from, uint32_t length, const uint8_t* now, uint32_t word) {
    if (now != nullptr)
      memcpy(out + (from - addr), now, length);
    else
      for (uint32_t a = from; a < from + length; ++a)
        out[a - addr] = uint8_t(word >> (8 * (a % 4)));
    return true;
  });
}

void Store::write_word(uint32_t addr, uint32_t size, uint32_t word) {
  Piece p;
  p.end = addr + size, p.kind = kWord, p.n = word;
  cut(addr, p.end);
  pieces_.emplace(addr, p);
}

bool Store::write_bytes(uint32_t addr, uint32_t size, const uint8_t* bytes) {
  if (size == 0) return false;
  const bool one_word = uniform(bytes, size);
  if (one_word && addr % 4 == 0) {
    uint32_t w;
    memcpy(&w, bytes, 4);
    write_word(addr, size, w);
    return true;
  }
  // Bytes that are already there leave the content as it is (a FlushDataCache of unchanged
  // vertices).
  if (same(addr, size, bytes)) return one_word;
  Piece p;
  p.end = addr + size, p.kind = kBytes, p.n = unique(), p.bytes = bytes;
  cut(addr, p.end);
  pieces_.emplace(addr, p);
  return one_word;
}

Store::Piece Store::gap(uint32_t addr, uint32_t size, bool by_content) {
  Piece p;
  p.end = addr + size, p.len = size;
  const uint8_t* bytes = at(addr, size);
  if (!by_content || bytes == nullptr ||
      (memory_.pending != nullptr && memory_.pending(memory_.ctx, addr, size))) {
    p.n = mix(mix(kAddress, addr), size);
    return p;
  }
  auto found = gaps_.find({addr, size});
  if (found != gaps_.end()) return found->second;
  if (uniform(bytes, size) && addr % 4 == 0) {
    uint32_t w;
    memcpy(&w, bytes, 4);
    p.kind = kWord, p.n = w;
  } else {
    p.n = hash(kContent, bytes, size);
  }
  gaps_.emplace(std::make_pair(addr, size), p);
  return p;
}

uint64_t Store::number(uint32_t addr, uint32_t size) {
  const uint32_t end = addr + size;
  auto it = pieces_.upper_bound(addr);
  if (it != pieces_.begin()) {
    auto before = it;
    --before;
    if (before->second.end > addr) it = before;
  }
  // Nothing of it written: memory as it was, named by its place.
  if (it == pieces_.end() || it->first >= end) return mix(mix(kAddress, addr), size);
  const Piece& first = it->second;
  if (it->first <= addr && first.end >= end) {  // one piece holds all of it
    if (first.kind == kNumber && first.off + (addr - it->first) == 0 && first.len == size)
      return first.n;
    if (first.kind == kWord) return mix(mix(kWordSeed, first.n), size);
  }
  uint64_t unwritten = size;
  for (auto p = it; p != pieces_.end() && p->first < end; ++p)
    unwritten -= (p->second.end < end ? p->second.end : end) - (p->first > addr ? p->first : addr);
  const bool by_content = unwritten <= kGapBytes;
  uint64_t h = mix(kComposite, size);
  // Adjacent parts of the same content are one part, so that how a range was written does not
  // change its number.
  Piece run;
  uint32_t run_at = 0, run_end = 0;
  bool have = false;
  const auto emit = [&] {
    if (!have) return;
    h = mix(h ^ (run_at - addr), uint64_t(run_end - run_at) << 32 | run.kind);
    h = mix(h ^ run.n, run.kind == kWord ? 0 : uint64_t(run.off) << 32 | run.len);
  };
  const auto add = [&](uint32_t start, uint32_t stop, const Piece& p) {
    if (have && start == run_end && p.kind == run.kind && p.n == run.n &&
        (p.kind == kWord || (p.off == run.off + (run_end - run_at) && p.len == run.len))) {
      run_end = stop;
      return;
    }
    emit();
    run = p, run_at = start, run_end = stop, have = true;
  };
  uint32_t at_addr = addr;
  for (; it != pieces_.end() && it->first < end; ++it) {
    if (it->first > at_addr) add(at_addr, it->first, gap(at_addr, it->first - at_addr, by_content));
    Piece p = it->second;
    const uint32_t start = it->first > addr ? it->first : addr;
    const uint32_t stop = p.end < end ? p.end : end;
    advance(p, start - it->first);
    add(start, stop, p);
    at_addr = stop;
  }
  if (at_addr < end) add(at_addr, end, gap(at_addr, end - at_addr, by_content));
  if (have && run.kind == kWord && run_at == addr && run_end == end)
    return mix(mix(kWordSeed, run.n), size);
  if (have && run.kind == kNumber && run_at == addr && run_end == end && run.off == 0 &&
      run.len == size)
    return run.n;
  emit();
  return h;
}

void Store::copy(uint32_t dst, uint32_t src, uint32_t size) {
  if (size == 0) return;
  const uint32_t end = src + size;
  std::vector<std::pair<uint32_t, Piece>> moved;
  auto it = pieces_.upper_bound(src);
  if (it != pieces_.begin()) {
    auto before = it;
    --before;
    if (before->second.end > src) it = before;
  }
  uint32_t at_addr = src;
  const auto put = [&](uint32_t start, uint32_t stop, Piece p) {
    p.end = dst + (stop - src);
    moved.emplace_back(dst + (start - src), p);
  };
  const auto put_gap = [&](uint32_t to) {
    Piece p = gap(at_addr, to - at_addr, to - at_addr <= kGapBytes);
    put(at_addr, to, p);
  };
  for (; it != pieces_.end() && it->first < end; ++it) {
    if (it->first > at_addr) put_gap(it->first);
    Piece p = it->second;
    const uint32_t start = it->first > src ? it->first : src;
    const uint32_t stop = p.end < end ? p.end : end;
    advance(p, start - it->first);
    put(start, stop, p);
    at_addr = stop;
  }
  if (at_addr < end) put_gap(end);
  cut(dst, dst + size);
  for (const auto& m : moved) pieces_.emplace(m.first, m.second);
}

}  // namespace content
