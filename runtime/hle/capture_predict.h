// Which pages of the linear heap the game is likely to write before the next compare
// (capture.cpp, issue #309). A guess only: nothing recorded depends on it, and it starts empty,
// after a savestate too.
//
// The game fills buffers in turn: on the host, over 12000 guest frames of a recorded play, 80 %
// of a frame's written pages had been written 2 frames before and 3 % 1 frame before, at the same
// place among the frame's compares. So there is one list of pages for each compare of an even and
// of an odd frame. Half the writes left the page's bytes as they were, and on a page that is open
// already such a write cannot be seen (no fault, nothing differs): a page stays on its list for
// kCredit intervals in which no write was seen.
#ifndef RUNTIME_HLE_CAPTURE_PREDICT_H_
#define RUNTIME_HLE_CAPTURE_PREDICT_H_

#include <stdint.h>

#include <algorithm>

namespace capture_predict {

constexpr uint32_t kCredit = 3;
// Compares of a frame that have a list and pages on one; what is past either is not predicted.
// In play (issue #309) a frame has 33 compares or 1, and the interval after the 33rd, up to the
// next frame's only compare, is the one with the most writes: 32 lists left it out.
constexpr uint32_t kSlots = 64, kPagesPerSlot = 512;

struct List {
  uint32_t n;
  uint16_t page[kPagesPerSlot];    // ascending
  uint8_t credit[kPagesPerSlot];
};

class Predictor {
 public:
  // A new frame: its compares count from the first again.
  void frame(uint32_t number) { parity_ = number & 1, compare_ = 0; }

  // A compare ends the interval that began at the one before: written[0, n), ascending, are the
  // pages it found written. They go on that interval's list; the others on it lose a credit.
  // Then the next interval begins, and its list is returned (nullptr: none).
  const List* next(const uint16_t* written, uint32_t n) {
    if (open_ != nullptr) update(*open_, written, n);
    open_ = compare_ < kSlots ? &lists_[parity_][compare_] : nullptr;
    ++compare_;
    return open_;
  }

 private:
  static void update(List& list, const uint16_t* written, uint32_t n) {
    List merged;
    merged.n = 0;
    uint32_t a = 0, b = 0;
    while ((a < list.n || b < n) && merged.n < kPagesPerSlot) {
      if (b == n || (a < list.n && list.page[a] < written[b])) {
        if (list.credit[a] > 1) {
          merged.page[merged.n] = list.page[a];
          merged.credit[merged.n++] = uint8_t(list.credit[a] - 1);
        }
        ++a;
      } else {
        a += a < list.n && list.page[a] == written[b] ? 1u : 0u;
        merged.page[merged.n] = written[b++];
        merged.credit[merged.n++] = kCredit;
      }
    }
    list.n = merged.n;
    std::copy(merged.page, merged.page + merged.n, list.page);
    std::copy(merged.credit, merged.credit + merged.n, list.credit);
  }

  List lists_[2][kSlots];
  List* open_ = nullptr;   // the list of the interval running
  uint32_t parity_ = 0, compare_ = 0;
};

}  // namespace capture_predict

#endif  // RUNTIME_HLE_CAPTURE_PREDICT_H_
