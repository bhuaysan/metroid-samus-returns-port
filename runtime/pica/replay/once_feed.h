// Draw-once's plans as a function of the records alone (once.h, #272). The feed owns all a plan
// reads: the processor, which walks the records' lists itself, a shadow of VRAM and the linear
// heap that only MEMORY records write, the ranges the GPU has written since (which memory does
// not hold), and the mirrors its own plans left owed. So a plan can be made before the frames
// before it are replayed, on any thread; it holds no pointer into the record. No GL.
//
// A plan stays right however the frames before it were replayed: a mirror it takes to be owed
// holds the primary's content or, drawn or restored meanwhile, holds it already.
#pragma once

#include <stdint.h>

#include <map>
#include <vector>

#include "content.h"
#include "once.h"
#include "pica.h"

namespace once {

class Feed {
 public:
  Feed() = default;
  Feed(const Feed&) = delete;
  Feed& operator=(const Feed&) = delete;
  ~Feed();

  // Takes over where the replay stands: its processor and its memory, which holds all of it
  // (before the first record, or of a loaded state). False when out of memory.
  bool open(const pica::Gpu& gpu, const uint8_t* vram, const uint8_t* linear, uint32_t linear_bytes);
  bool opened() const { return vram_ != nullptr; }
  // The plan of the next frame record (`size` bytes, checked by the caller); every record must
  // be given, once, in order. Why it gave up on the frame, or nullptr.
  const char* plan(const uint8_t* frame, uint32_t size, Plan* plan);
  // The mirrors the last plan took as owed at its frame's start.
  const std::vector<Owed>& owed_before() const { return owed_before_; }

 private:
  bool gpu_written(uint32_t addr, uint32_t size) const;
  void write(const Planner::Write& w);

  Planner planner_;
  uint8_t* vram_ = nullptr;
  uint8_t* linear_ = nullptr;
  uint32_t linear_bytes_ = 0;
  std::map<uint32_t, uint32_t> gpu_;  // start -> end of what the GPU wrote, apart
  std::vector<Owed> owed_, owed_before_;
};

}  // namespace once
