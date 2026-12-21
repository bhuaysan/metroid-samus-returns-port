// The on-time count (app/jni/ontime.h) case by case and on a synthetic 30 fps stretch. Prints
// "PASS ontime" last, or "FAIL ..." lines and exits 1.
//   classify  equal refreshes and VBlanks on time (2/2, 3/3, 1/1); more refreshes late (3/2),
//             fewer early (1/2, the same refresh 0/2); a picture the app did not present leaves
//             the next one 4 VBlanks after the one shown before it: on time at 4 refreshes, late
//             at 6, early at 2; the game's own gap of 4 VBlanks or more is a pause whatever the
//             refreshes (4 at 2 refreshes, 9 at 9), a gap of 3 is not
//   counts    late by 2 or more refreshes counted once more (4/2, 6/4), late by 1 not (3/2); the
//             share leaves the pauses out; since() is the difference of two counts
//   stretch   600 pictures every 2 VBlanks, the display on time but for one picture a refresh
//             late (3, then the next 1: one late, one early), one 3 refreshes late after a
//             picture the app skipped (6 refreshes for 4 VBlanks), and a load pause of 40
//             VBlanks: 595 on time, 2 late (1 by 2+), 1 early, 1 pause, share 595 of 598 (99.50 %)
#include "ontime.h"

#include <math.h>
#include <stdio.h>

namespace {

int g_fail = 0;
#define CHECK(c)                                     \
  do {                                               \
    if (!(c)) {                                      \
      printf("FAIL line %d: %s\n", __LINE__, #c);    \
      g_fail = 1;                                    \
    }                                                \
  } while (0)

}  // namespace

int main() {
  using ontime::classify;
  // classify(refreshes, vblanks, gap)
  CHECK(classify(2, 2, 2) == ontime::kOnTime);
  CHECK(classify(3, 3, 3) == ontime::kOnTime);
  CHECK(classify(1, 1, 1) == ontime::kOnTime);
  CHECK(classify(3, 2, 2) == ontime::kLate);
  CHECK(classify(1, 2, 2) == ontime::kEarly);
  CHECK(classify(0, 2, 2) == ontime::kEarly);
  CHECK(classify(4, 4, 2) == ontime::kOnTime);  // the picture before it not presented
  CHECK(classify(6, 4, 2) == ontime::kLate);
  CHECK(classify(2, 4, 2) == ontime::kEarly);
  CHECK(classify(2, 4, 4) == ontime::kPause);
  CHECK(classify(9, 9, 9) == ontime::kPause);
  CHECK(classify(5, 3, 3) == ontime::kLate);    // a gap of 3 is no pause
  CHECK(ontime::kPauseVBlanks == 4);

  ontime::Counts c;
  c.add(3, 2, 2);
  CHECK(c.late == 1 && c.late2 == 0);
  c.add(4, 2, 2);
  CHECK(c.late == 2 && c.late2 == 1);
  c.add(6, 4, 2);
  CHECK(c.late == 3 && c.late2 == 2);
  c.add(2, 2, 2);
  c.add(1, 2, 2);
  c.add(30, 30, 30);
  CHECK(c.on_time == 1 && c.early == 1 && c.pauses == 1 && c.counted() == 5);
  CHECK(fabs(c.share() - 20.0) < 1e-9);
  const ontime::Counts before = c;
  c.add(2, 2, 2);
  c.add(5, 2, 2);
  const ontime::Counts d = c.since(before);
  CHECK(d.on_time == 1 && d.late == 1 && d.late2 == 1 && d.early == 0 && d.pauses == 0);
  CHECK(ontime::Counts().share() == 100.0);

  // The stretch: frames every 2 VBlanks, shown every 2 refreshes.
  ontime::Counts s;
  for (int i = 0; i < 595; ++i) s.add(2, 2, 2);
  s.add(3, 2, 2);  // a refresh late
  s.add(1, 2, 2);  // the next one back on the grid
  s.add(6, 4, 2);  // the app skipped a picture; this one 2 refreshes behind as well
  s.add(41, 40, 40);  // a load: the game drew nothing for 40 VBlanks
  printf("stretch: on time %llu, late %llu (2+ %llu), early %llu, pauses %llu, share %.2f %%\n",
         (unsigned long long)s.on_time, (unsigned long long)s.late, (unsigned long long)s.late2,
         (unsigned long long)s.early, (unsigned long long)s.pauses, s.share());
  CHECK(s.on_time == 595 && s.late == 2 && s.late2 == 1 && s.early == 1 && s.pauses == 1);
  CHECK(fabs(s.share() - 100.0 * 595 / 598) < 1e-9);

  // why_late: a picture due at the refresh 100 ms (vblank 1 ms long, so it starts at 99 ms), the
  // margin 11 ms, so a queue at 88 ms or before reaches it; times in ns.
  {
    using ontime::why_late;
    const int64_t ms = 1000000, P = 16666667, due = 100 * ms, L = 1 * ms, M = 11 * ms;
    const int64_t later = due + P;
    CHECK(why_late(10 * ms, 20 * ms, 30 * ms, 0, due, L, M, P) == ontime::kWhyUnqueued);
    CHECK(why_late(10 * ms, 20 * ms, 30 * ms, due, due, L, M, P) == ontime::kWhyFlip);
    CHECK(why_late(10 * ms, 20 * ms, 30 * ms, due - P, due, L, M, P) == ontime::kWhyFlip);
    CHECK(why_late(10 * ms, 20 * ms, 88 * ms, later, due, L, M, P) == ontime::kWhyQueue);
    CHECK(why_late(10 * ms, 20 * ms, 88 * ms + 1, later, due, L, M, P) == ontime::kWhyMargin);
    CHECK(why_late(10 * ms, 20 * ms, 99 * ms, later, due, L, M, P) == ontime::kWhyMargin);
    CHECK(why_late(99 * ms + 1, 99 * ms + 2, 99 * ms + 3, later, due, L, M, P) == ontime::kWhyGuest);
    CHECK(why_late(99 * ms, 99 * ms + 2, 99 * ms + 3, later, due, L, M, P) == ontime::kWhyBacklog);
    CHECK(why_late(90 * ms, 99 * ms, 99 * ms + 3, later, due, L, M, P) == ontime::kWhyRender);
    CHECK(why_late(90 * ms, 99 * ms, 99 * ms + 3, later, due, L, 0, P) == ontime::kWhyRender);
    CHECK(why_late(90 * ms, 95 * ms, 99 * ms, later, due, L, 0, P) == ontime::kWhyQueue);
    CHECK(ontime::why_name(ontime::kWhyMargin)[0] == 'm' &&
          ontime::why_name(ontime::kWhyRender)[0] == 'r');
  }

  if (g_fail != 0) return 1;
  printf("PASS ontime\n");
  return 0;
}
