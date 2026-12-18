#include "dsp_voice_test.h"

// The DSP keeps each input's state across audio frames and areas, applies a field only when its
// dirty flag is set, clears the flags it applied, and reports the input status in both areas
// (3dbrew "DSP Memory Region"; the dirty masks are ipc_dsp.cpp's ASSUMPTION). The game writes
// deltas into the area of the frame's parity, so frame 2 below writes nothing into area 0 and
// the voice still plays; frame 3 comes back to area 1, whose start must not be applied a second
// time.
void test_main(void) {
  dv_setup();
  // Frame 1, area 1: start input 3 - 1000 samples, buffer id 7, rate 1.0, sync count 2.
  dv_start(3, 1000, 7, 0, DV_F32_1, 2);
  dv_frame();
  CHECK(dv_status_is(3, 1, 0, 2, 160, 7));            // one frame of 160 samples at 1.0
  CHECK(dv_r32(DV_CONFIG(DV_AREA1, 3)) == 0);          // the applied flags are cleared
  CHECK(dv_status_is(2, 0, 0, 0, 0, 0));               // an input never started
  // Frame 2, area 0, nothing written: the state is the DSP's own.
  dv_frame();
  CHECK(dv_status_is(3, 1, 0, 2, 320, 7));
  // Frame 3, area 1 again, nothing new: the start is not applied twice.
  dv_frame();
  CHECK(dv_status_is(3, 1, 0, 2, 480, 7));
  // Frame 4: the rate alone - half the native rate.
  volatile uint8_t* c = DV_CONFIG(dv_area(), 3);
  dv_w32(c + 52, DV_F32_HALF);
  dv_dirty(c, DV_RATE);
  dv_frame();
  CHECK(dv_status_is(3, 1, 0, 2, 560, 7));
  // Frame 5: a new sync count alone is echoed.
  c = DV_CONFIG(dv_area(), 3);
  dv_w16(c + 162, 3);
  dv_dirty(c, DV_SYNC);
  dv_frame();
  CHECK(dv_status_is(3, 1, 0, 3, 640, 7));
  // Frame 6: the stop path: active 0, then the reset flag.
  c = DV_CONFIG(dv_area(), 3);
  c[160] = 0;
  dv_dirty(c, DV_ACTIVE | DV_RESET);
  dv_frame();
  CHECK(dv_status_is(3, 0, 0, 3, 0, 7));
  // Frame 7: active again without a buffer: nothing plays.
  c = DV_CONFIG(dv_area(), 3);
  c[160] = 1;
  dv_dirty(c, DV_ACTIVE);
  dv_frame();
  CHECK(dv_status_is(3, 0, 0, 3, 0, 7));
  // Frame 8: the DSP status's dropped-frame count (+2) is the DSP's: none.
  dv_w16(DV_DSP_STATUS(DV_AREA0) + 2, 0x1234);
  dv_w16(DV_DSP_STATUS(DV_AREA1) + 2, 0x1234);
  dv_frame();
  CHECK(dv_r16(DV_DSP_STATUS(DV_AREA0) + 2) == 0 && dv_r16(DV_DSP_STATUS(DV_AREA1) + 2) == 0);
  PASS("dsp_voice_state");
}
