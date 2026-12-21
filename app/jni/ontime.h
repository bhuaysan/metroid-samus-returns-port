// Whether a new picture reached its screen's display on time. A new picture is on time when its
// interval to the picture before it, in refreshes, equals their distance in guest VBlanks. A
// picture 4 or more guest VBlanks after the one before it is a load pause (the game itself drew
// nothing): left out, counted apart. The interval is on the display's own clock (the
// present times of two new pictures in a row on one screen, in refreshes rounded); the distance
// is the difference of the two pictures' frame numbers, since the guest publishes one frame
// record per VBlank pair (runtime/hle/threads.cpp idle_vblank: capture_frame(g_frames) at each
// pair, and the boundary's frame k is in slot k, runtime/shared/boundary.h publish()).
//
// "The one before it" is read twice, as the two halves of the rule name two things:
//   the distance  to the picture before it on the display (the last one shown on that screen),
//                 so that a picture the app did not present (skip_present) leaves the next one
//                 late, not on time;
//   the pause     to the game's own new picture before it (the frame before it whose screens
//                 changed, shown or not), so that only a stretch where the game drew nothing is
//                 a load pause, never one where the app fell behind.
// A late picture (more refreshes than VBlanks) is counted, and once more when it is 2 or more
// refreshes late; an early one (fewer refreshes, the same refresh included) is neither on time
// nor late. The on-time share is on time / (on time + late + early): the pauses are left out.
#ifndef APP_JNI_ONTIME_H
#define APP_JNI_ONTIME_H

#include <stdint.h>

namespace ontime {

constexpr int64_t kPauseVBlanks = 4;  // 4 or more guest VBlanks with no new picture

enum Kind : int { kOnTime = 0, kLate, kEarly, kPause };

// `refreshes`: the interval to the picture before it on the display, in refreshes rounded (0: in
// the same refresh); `vblanks`: the guest VBlanks between the two pictures' frames; `gap`: the
// guest VBlanks since the game's own new picture before this one.
inline Kind classify(int64_t refreshes, int64_t vblanks, int64_t gap) {
  if (gap >= kPauseVBlanks) return kPause;
  if (refreshes == vblanks) return kOnTime;
  return refreshes > vblanks ? kLate : kEarly;
}

struct Counts {
  uint64_t on_time = 0, late = 0, late2 = 0, early = 0, pauses = 0;  // late2: of late, by 2+
  void add(int64_t refreshes, int64_t vblanks, int64_t gap) {
    switch (classify(refreshes, vblanks, gap)) {
      case kOnTime: ++on_time; break;
      case kLate:
        ++late;
        if (refreshes - vblanks >= 2) ++late2;
        break;
      case kEarly: ++early; break;
      case kPause: ++pauses; break;
    }
  }
  uint64_t counted() const { return on_time + late + early; }
  // The share on time, in percent of the pictures counted (100 when none is).
  double share() const { return counted() == 0 ? 100.0 : 100.0 * double(on_time) / double(counted()); }
  Counts since(const Counts& before) const {
    Counts d;
    d.on_time = on_time - before.on_time, d.late = late - before.late;
    d.late2 = late2 - before.late2, d.early = early - before.early;
    d.pauses = pauses - before.pauses;
    return d;
  }
};

// Why a late picture missed the refresh it was due at. Times CLOCK_MONOTONIC ns: `pub` the
// guest's publish of its frame, `recv` the app's receive of it, `queued` the moment the app chose
// its refresh (queue_picture, just before the swap), `target` that refresh (0: not queued), `due`
// the refresh it was due at (the picture before it on the display plus its distance in guest
// VBlanks), `latency` the display's composite-to-present latency (the vblank's length: a refresh
// is reached by a flip submitted before its vblank starts, due - latency), `margin` the queue
// margin picture_refresh keeps before that start, `period` a refresh. The first that fits:
//   unqueued  no refresh was chosen for it (no display timing)
//   flip      queued for its due refresh or before, shown later: the flip missed its vblank
//   queue     queued in time for its due refresh (margin included) and still given a later one:
//             the queue's own cadence (picture_refresh counts from the last picture's target,
//             `due` from its present)
//   margin    queued after due - latency - margin but not after due - latency: without the margin
//             it would have been queued for the refresh it was due at
//   guest     published after due - latency: the guest's frame came too late for any present
//   backlog   published in time, received after due - latency: the app was still busy before it
//   render    received in time, queued after due - latency: the app's own work on this picture
enum Why : int {
  kWhyUnqueued = 0, kWhyFlip, kWhyQueue, kWhyMargin, kWhyGuest, kWhyBacklog, kWhyRender
};
inline const char* why_name(Why w) {
  static const char* const kNames[] = {"unqueued", "flip",    "queue", "margin",
                                       "guest",    "backlog", "render"};
  return kNames[w];
}
inline Why why_late(int64_t pub, int64_t recv, int64_t queued, int64_t target, int64_t due,
                    int64_t latency, int64_t margin, int64_t period) {
  if (target == 0) return kWhyUnqueued;
  if (target <= due + period / 2) return kWhyFlip;
  const int64_t start = due - latency;  // the due refresh's vblank starts
  if (queued <= start - margin) return kWhyQueue;
  if (queued <= start) return kWhyMargin;
  if (pub > start) return kWhyGuest;
  if (recv > start) return kWhyBacklog;
  return kWhyRender;
}

}  // namespace ontime

#endif  // APP_JNI_ONTIME_H
