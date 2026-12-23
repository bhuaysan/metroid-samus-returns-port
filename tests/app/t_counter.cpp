// R3's counter (app/jni/counter.h) on a synthetic display clock: the present times of new
// pictures on a 60 Hz display (16.67 ms refreshes). Prints "PASS counter" last, or "FAIL ..."
// lines and exits 1.
//   rate     every second refresh for 3 s: 30 a second; every refresh: 60; intervals of 2 and 3
//            refreshes in turn: 24; nothing before the first second is complete (-1); a stall:
//            the seconds without a picture count 0 (closed by advance() alone, no picture
//            coming), then the rate is back; a present time resolved after its second was closed
//            is not counted into the next
//   digits   the segments of 0-9; "30" is 5 + 6 rectangles, each inside the 48-pixel bar above
//            the RG DS's top image (y from the bottom: 432-479 of 480), left to right, none
//            overlapping the next digit; 1234 shows 999; 7 is 3 rectangles
#include "counter.h"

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

constexpr int64_t kRefresh = 16666667;
constexpr int64_t kT0 = 5000000000;  // the display's clock at the first picture

// Pictures every `step` refreshes (alternating with `step2` when not 0) from refresh `from` to
// refresh `to`; returns the rate after each whole second as seen at the next picture.
void run(counter::Rate& r, int from, int to, int step, int step2 = 0) {
  bool alt = false;
  for (int k = from; k < to; k += (alt && step2 != 0) ? step2 : step, alt = !alt)
    r.picture(kT0 + k * kRefresh);
}

}  // namespace

int main() {
  {  // 30 a second
    counter::Rate r;
    CHECK(r.last == -1);
    run(r, 0, 58, 2);  // the first second's pictures (0..56): not complete yet
    CHECK(r.last == -1);
    run(r, 58, 180, 2);
    CHECK(r.last == 30);
  }
  {  // 60 a second
    counter::Rate r;
    run(r, 0, 181, 1);
    CHECK(r.last == 60);
  }
  {  // 2 and 3 refreshes in turn: 2 pictures every 5 refreshes, 24 a second
    counter::Rate r;
    run(r, 0, 300, 2, 3);
    CHECK(r.last == 24);
  }
  {  // a stall: seconds with no picture count 0, closed by advance() alone, then 30 again
    counter::Rate r;
    run(r, 0, 120, 2);                 // second 0 (refreshes 0-59) closed: 30; second 1 open
    CHECK(r.last == 30);
    r.advance(kT0 + 150 * kRefresh);   // closes second 1 (refreshes 60-119): 30
    CHECK(r.last == 30);
    r.advance(kT0 + 185 * kRefresh);   // closes second 2: no picture in it
    CHECK(r.last == 0);
    r.advance(kT0 + 245 * kRefresh);   // closes second 3: none either
    CHECK(r.last == 0);
    run(r, 246, 420, 2);               // second 4 from refresh 246 has 27, second 5 whole has 30
    CHECK(r.last == 30);
  }
  {  // a jump over more than one second at once: the last whole second had no picture, 0
    counter::Rate r;
    run(r, 0, 120, 2);                 // second 1 open with 30 pictures
    r.advance(kT0 + 245 * kRefresh);   // closes seconds 1, 2 and 3 at once: second 3 had none
    CHECK(r.last == 0);
  }
  {  // a present time resolved after its second was closed: dropped, not counted into the next
    counter::Rate r;
    run(r, 0, 120, 2);
    r.advance(kT0 + 125 * kRefresh);   // second 1 closed with 30, second 2 open
    CHECK(r.last == 30);
    r.picture(kT0 + 118 * kRefresh);   // late: second 1's
    run(r, 120, 181, 2);
    CHECK(r.last == 30);
  }
  {  // a source that tells times late (VK_GOOGLE_display_timing: after four later presents): the
     // app closes seconds 500 ms behind (app.cpp), so times told 300 ms late are all counted
    counter::Rate r;
    int shown = 0;
    for (int k = 0; k <= 200; ++k) {  // every 2 refreshes a picture, its time 18 refreshes later
      const int64_t now = kT0 + k * kRefresh;
      r.advance(now - 500000000);
      if (k >= 18 && k % 2 == 0) r.picture(kT0 + (k - 18) * kRefresh), ++shown;
    }
    CHECK(shown > 60 && r.last == 30);
  }
  {  // the digits
    const int segs[10] = {6, 2, 5, 5, 4, 5, 6, 3, 7, 6};
    for (int d = 0; d < 10; ++d) CHECK(__builtin_popcount(counter::kSegments[d]) == segs[d]);
    int rc[21][4];
    const int n = counter::rects(30, 12, 11, 480, rc);
    CHECK(n == 11);
    for (int k = 0; k < n; ++k) {
      CHECK(rc[k][2] > 0 && rc[k][3] > 0);
      CHECK(rc[k][1] >= 432 && rc[k][1] + rc[k][3] <= 480);   // inside the bar above the image
      const bool first = k < 5;                                 // "3" first, then "0"
      const int left = first ? 12 : 12 + counter::kDigitW + counter::kGap;
      CHECK(rc[k][0] >= left && rc[k][0] + rc[k][2] <= left + counter::kDigitW);
    }
    CHECK(counter::rects(1234, 12, 11, 480, rc) == 18);   // 999: three nines of 6 segments
    CHECK(counter::rects(7, 12, 11, 480, rc) == 3);
    CHECK(counter::rects(0, 12, 11, 480, rc) == 6);
  }
  if (g_fail) return 1;
  printf("PASS counter\n");
  return 0;
}
