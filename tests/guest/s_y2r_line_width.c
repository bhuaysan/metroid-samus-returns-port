// expect-stop: y2r:u SetInputLineWidth 12
#include "y2r_test.h"
// The converter's width is in 8-pixel units (gbatek "3DS Video Y2R Registers",
// Y2R_WIDTH): 12 is inside SetInputLineWidth's s16 range 8-1016 but no multiple of 8, and a
// conversion of it would put a 12-pixel line's second 8x8 tile past the picture's output bytes.
void test_main(void) {
  const uint32_t y2r = y2r_session();
  y2r_word(y2r, 0x001A0040u, 12);                     // SetInputLineWidth 12
  PASS("s_y2r_line_width");   // reaching this line is the failure
}
