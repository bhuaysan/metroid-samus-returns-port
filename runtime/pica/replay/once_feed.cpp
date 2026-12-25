// Draw-once's plans from the records alone (once_feed.h).
#include "once_feed.h"

#include <stdlib.h>
#include <string.h>

#include "../../shared/fill_record.h"

namespace once {
namespace {

constexpr uint32_t kFcramPhysical = 0x20000000;  // targets.h

// Copies the pages of `from` that hold anything into `to`, which is all zero: the others are
// not made resident.
void copy_written(uint8_t* to, const uint8_t* from, uint32_t bytes) {
  static const uint8_t kZero[4096] = {};
  for (uint32_t at = 0; at < bytes; at += sizeof kZero) {
    const uint32_t n = bytes - at < sizeof kZero ? bytes - at : uint32_t(sizeof kZero);
    if (memcmp(from + at, kZero, n) != 0) memcpy(to + at, from + at, n);
  }
}

}  // namespace

Feed::~Feed() {
  free(vram_);
  free(linear_);
}

bool Feed::open(const pica::Gpu& gpu, const uint8_t* vram, const uint8_t* linear,
                uint32_t linear_bytes) {
  uint8_t* v = static_cast<uint8_t*>(calloc(pica::kVramBytes, 1));
  uint8_t* l = static_cast<uint8_t*>(calloc(linear_bytes, 1));
  if (v == nullptr || l == nullptr) {
    free(v);
    free(l);
    return false;
  }
  copy_written(v, vram, pica::kVramBytes);
  copy_written(l, linear, linear_bytes);
  vram_ = v, linear_ = l, linear_bytes_ = linear_bytes;
  gpu_.clear();
  owed_.clear();
  planner_.follow(gpu);
  return true;
}

bool Feed::gpu_written(uint32_t addr, uint32_t size) const {
  auto it = gpu_.lower_bound(addr + size);
  return it != gpu_.begin() && (--it)->second > addr;
}

void Feed::write(const Planner::Write& w) {
  uint32_t start = w.addr, end = w.addr + w.size;
  auto it = gpu_.upper_bound(start);
  if (it != gpu_.begin()) {
    auto before = it;
    --before;
    if (before->second >= start) it = before;
  }
  if (w.bytes == nullptr) {  // the GPU's: joined with what it meets
    while (it != gpu_.end() && it->first <= end) {
      if (it->first < start) start = it->first;
      if (it->second > end) end = it->second;
      it = gpu_.erase(it);
    }
    gpu_[start] = end;
    return;
  }
  // A record's: memory holds these bytes, whatever the GPU wrote there before.
  while (it != gpu_.end() && it->first < end) {
    const uint32_t from = it->first, to = it->second;
    if (to <= start) {
      ++it;
      continue;
    }
    it = gpu_.erase(it);
    if (from < start) gpu_[from] = start;
    if (to > end) gpu_[end] = to;
  }
  uint8_t* at = w.addr >= kFcramPhysical ? linear_ + (w.addr - kFcramPhysical)
                                         : vram_ + (w.addr - pica::kVramPhysical);
  if (w.fill)
    fill_record::expand(at, w.bytes, w.size);
  else
    memcpy(at, w.bytes, w.size);
}

const char* Feed::plan(const uint8_t* frame, uint32_t size, Plan* plan) {
  content::Memory memory;
  memory.vram = vram_;
  memory.linear = linear_;
  memory.ctx = this;
  memory.pending = [](void* ctx, uint32_t addr, uint32_t bytes) {
    return static_cast<const Feed*>(ctx)->gpu_written(addr, bytes);
  };
  owed_before_ = owed_;
  planner_.plan(frame, size, memory, owed_, plan);
  // The walk read memory as the frame found it; what the frame writes is applied now.
  for (const Planner::Write& w : planner_.writes()) write(w);
  if (planner_.refusal() != nullptr)
    owed_.clear();  // the replay restores them before the frame
  else
    owed_ = plan->owed;
  return planner_.refusal();
}

}  // namespace once
