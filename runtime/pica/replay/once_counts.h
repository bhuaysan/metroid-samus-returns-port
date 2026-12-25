// What draw-once (once.h, #262) did, summed over a replay's frames.
#pragma once

#include <stdint.h>

namespace once {

struct Counts {
  uint64_t frames = 0;    // frames walked
  uint64_t planned = 0;   // of them with draws left out
  uint64_t refused = 0;   // of them given up on whole (Planner::refusal)
  uint64_t draws = 0;     // draws of the walked frames
  uint64_t skipped = 0;   // of them left out
  uint64_t restores = 0;  // buffers given another's content: GL copies,
  uint64_t swaps = 0;     //   GL buffers handed over without a copy,
  uint64_t by_memory = 0; //   and copies in memory (GL held no source)
  uint64_t redirects = 0; // copies and transfers taken from the first buffer
  uint64_t owed = 0;      // second buffers left stale at a frame's end
  uint64_t differ = 0;    // frames the check planned otherwise (once_run.h, plan_check)
  uint64_t ns = 0;        // numbering and planning, on whichever thread
  uint64_t wait_ns = 0;   // the replay waited for the planner's thread (once_ahead.h)
};

}  // namespace once
