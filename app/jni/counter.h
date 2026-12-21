// The counter R3 shows or hides: how many new pictures the top screen's display showed in the
// last second (the display's present times of new pictures, not the swaps), and the seven-segment
// rectangles of its digits in the bar above the top screen's image. Digits only, no statistics.
#ifndef APP_JNI_COUNTER_H
#define APP_JNI_COUNTER_H

#include <stdint.h>

namespace counter {

constexpr int64_t kSecond = 1000000000;

// New pictures per second by their present times: the times fall into whole seconds counted from
// the first picture's; when a time reaches the next second, the second before is complete and its
// count is the rate. A second with no picture counts 0 (advance() closes seconds no picture
// closes). A present time before the open second (resolved too late) is not counted.
struct Rate {
  int64_t start = 0;     // the open second's beginning; 0 before the first picture
  uint32_t open = 0;     // pictures in the open second
  int32_t last = -1;     // the last complete second's count; -1 before the first is complete
  void advance(int64_t t) {
    if (start == 0) return;
    if (t >= start + kSecond) {
      const int64_t seconds = (t - start) / kSecond;
      last = seconds == 1 ? int32_t(open) : 0;   // a second later than the next: it had none
      open = 0;
      start += seconds * kSecond;
    }
  }
  void picture(int64_t t) {
    if (start == 0) start = t;
    advance(t);
    if (t >= start) ++open;
  }
};

// The segments of a digit's seven: bit 0 top, 1 top right, 2 bottom right, 3 bottom, 4 bottom
// left, 5 top left, 6 middle.
constexpr uint8_t kSegments[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
// A digit's box and stroke, in surface pixels: on the RG DS's top surface (640x480, the image at
// y 48-431) the digits stand in the 48-pixel bar above the image.
constexpr int kDigitW = 14, kDigitH = 26, kStroke = 3, kGap = 6;

// The rectangles of `value` (0-999, a larger one shows 999) as digits whose boxes' top-left
// corner is (x, top), counted from the surface's top left, on a surface `surface_h` high: each
// {x, y, w, h} with y from the bottom, as glScissor takes it. Returns how many (at most 21).
inline int rects(uint32_t value, int x, int top, int surface_h, int out[][4]) {
  if (value > 999) value = 999;
  char digits[4];
  int n = 0;
  do {
    digits[n++] = char(value % 10);
    value /= 10;
  } while (value != 0);
  const int half = (kDigitH - kStroke) / 2;   // the middle stroke's top, from the box's top
  int k = 0;
  for (int d = n - 1; d >= 0; --d, x += kDigitW + kGap) {
    const uint8_t s = kSegments[int(digits[d])];
    // {x, y from the top, w, h} of each segment in the box
    const int seg[7][4] = {{0, 0, kDigitW, kStroke},
                           {kDigitW - kStroke, 0, kStroke, half + kStroke},
                           {kDigitW - kStroke, half, kStroke, kDigitH - half},
                           {0, kDigitH - kStroke, kDigitW, kStroke},
                           {0, half, kStroke, kDigitH - half},
                           {0, 0, kStroke, half + kStroke},
                           {0, half, kDigitW, kStroke}};
    for (int i = 0; i < 7; ++i) {
      if ((s >> i & 1) == 0) continue;
      out[k][0] = x + seg[i][0];
      out[k][1] = surface_h - (top + seg[i][1] + seg[i][3]);
      out[k][2] = seg[i][2];
      out[k][3] = seg[i][3];
      ++k;
    }
  }
  return k;
}

}  // namespace counter

#endif  // APP_JNI_COUNTER_H
