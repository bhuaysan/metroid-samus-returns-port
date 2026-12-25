// The shape of the write tracking (capture.cpp; issue #295): what faults, what is protected, what
// is compared and what really changed, per guest frame, summed over windows of kWindow frames and
// printed to stderr as "guest: TRACK ..." lines. A developer's switch (--lever kLeverTrack); off,
// capture.cpp pays one load and a branch at each hook and nothing here runs.
#ifndef RUNTIME_HLE_CAPTURE_SHAPE_H_
#define RUNTIME_HLE_CAPTURE_SHAPE_H_

#include <stdint.h>

namespace capture_shape {

constexpr uint32_t kWindow = 100;   // guest frames

// The linear heap's first address, and its pages. Called once, before the game starts: prints
// what this kernel offers and the time of a fault and of an mprotect on this machine.
void start(uint32_t base, uint32_t pages);
// The write-fault handler let a write to page `i` through, in `ns` (signal safe).
void fault(uint32_t i, uint64_t ns);
// One mprotect call over `n` pages from `i`, `ns` long: to read-only, or back (signal safe).
void protect(uint32_t i, uint32_t n, bool read_only, uint64_t ns);
// A compare pass starts.
void pass();
// Page `i` was compared: `bytes` of it differ (0: equal).
void compared(uint32_t i, uint32_t bytes);
// A guest frame ended.
void frame(uint32_t number);

}  // namespace capture_shape

#endif  // RUNTIME_HLE_CAPTURE_SHAPE_H_
