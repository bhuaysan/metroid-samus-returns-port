#pragma once
#include <stdint.h>

// Where a screen's queued pictures land against the refresh they were queued for, in a measured
// run (profile >= 1; DisplayClock::poll). For each queued picture
// shown, in its screen's order: add(target, given, shown) with the refresh picture_refresh chose,
// the presentation time given to its swap (target less half the compositor's interval) and its
// display present time; a picture not shown, not read or not queued goes to broken, one shown
// but not queued also to presented. Late and early are the on-time counters' own (poll): shown
// more than half a period after or before `target`.
// offset: shown - target in tenths of a period, [k/10, (k+1)/10) at offset[k - kOffsetMin],
// with those below kOffsetMin / 10 periods in `below` and from kOffsetMax / 10 in `above`;
// phase: given less the latest present of this screen at or before it (the display's grid,
// read from its own present times), modulo a period, in tenths; `phase_undecided` when
// no present of the screen is known at or before `given` within kPhaseReach periods;
// an early picture after a late one, after one not late (on time or early), or undecided (the
// picture before it on this screen not shown, not read, not queued, or not in the window);
// pairs: a late picture directly followed by an early one, and an early one directly followed
// by a late one, on this screen.
// The present times are the display's own scan-out times (the display clock's present time): each
// is a refresh of the panel.
// ASSUMPTION: the panel's refresh period is `period` (kRefresh, 60 Hz) to well under a tenth of a
// period over kPhaseReach periods; flips if the measured refresh period differs from a whole
// period by more than 0.04 ms (a hundredth of a period over 4 periods).
// A header of its own so that tests/app/t_app.cpp checks it case by case (queue-phase).
struct QueuePhase {
  static constexpr int kOffsetMin = -30, kOffsetMax = 40; // tenths of a period: -3.0 .. +4.0
  static constexpr int kPhaseReach = 4; // periods back to a known present
  static constexpr int kHistory = 4; // presents kept, newest last
  enum : int { kUnknown = 0, kOnTime, kLate, kEarly };
  uint64_t offset[kOffsetMax - kOffsetMin] = {};
  uint64_t below = 0, above = 0;
  uint64_t phase[10] = {};
  uint64_t phase_undecided = 0;
  uint64_t early_after_late = 0, early_after_not_late = 0, early_undecided = 0;
  uint64_t late_then_early = 0, early_then_late = 0;
  int prev = kUnknown; // the state of the screen's picture before, as add judged it
  int64_t presents[kHistory] = {};
  int presents_n = 0;

// floor(x / d) for d > 0.
  static int64_t floor_div(int64_t x, int64_t d) { return x >= 0 ? x / d : -((-x + d - 1) / d); }
  void presented(int64_t shown) {
    if (presents_n == kHistory) {
      for (int k = 1; k < kHistory; ++k) presents[k - 1] = presents[k];
      --presents_n;
    }
    presents[presents_n++] = shown;
  }
  void broken() { prev = kUnknown; }
// The screen changed its surface: the presents known are another surface's.
  void forget() { presents_n = 0, prev = kUnknown; }
// The window starts: counts to 0, the picture before not counted in it.
  void clear() {
    const int64_t keep[kHistory] = {presents[0], presents[1], presents[2], presents[3]};
    const int n = presents_n;
    *this = QueuePhase();
    for (int k = 0; k < kHistory; ++k) presents[k] = keep[k];
    presents_n = n;
  }
// The tenth of a period `given` lies after the latest present at or before it; -1 undecided.
  int phase_of(int64_t given, int64_t period) const {
    for (int k = presents_n - 1; k >= 0; --k) {
      if (presents[k] > given) continue;
      const int64_t d = given - presents[k];
      if (d > kPhaseReach * period) return -1;
      return int((d % period) * 10 / period);
    }
    return -1;
  }
  void add(int64_t target, int64_t given, int64_t shown, int64_t period) {
    const int64_t o = floor_div((shown - target) * 10, period);
    if (o < kOffsetMin) ++below;
    else if (o >= kOffsetMax) ++above;
    else ++offset[o - kOffsetMin];
    const int ph = phase_of(given, period);
    if (ph < 0) ++phase_undecided;
    else ++phase[ph];
    const int state = shown < target - period / 2   ? kEarly
                      : shown > target + period / 2 ? kLate
                                                    : kOnTime;
    if (state == kEarly) {
      if (prev == kLate) ++early_after_late, ++late_then_early;
      else if (prev == kUnknown) ++early_undecided;
      else ++early_after_not_late;
    } else if (state == kLate && prev == kEarly) {
      ++early_then_late;
    }
    prev = state;
    presented(shown);
  }
};
