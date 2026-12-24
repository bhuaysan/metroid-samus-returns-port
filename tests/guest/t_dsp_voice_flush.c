#include "dsp_voice_test.h"

// Bit 4, "flush the queue": it drops the queued buffers (the entries taken from +76 and not yet
// playing) and keeps the playing buffer, its position and the filters; the masks are ipc_dsp.cpp's
// ASSUMPTION. Synthetic buffers; the buffer and status fields are 3dbrew "DSP Memory Region".
void test_main(void) {
  dv_setup();
  // Frame 1: input 4 plays 500 samples (id 1).
  dv_start(4, 500, 1, 0, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(4, 1, 0, 1, 160, 1));
  // Frame 2: two queued buffers (ids 2 and 3) wait behind it.
  dv_queue(4, 0, 200, 2, 0);
  dv_queue(4, 1, 300, 3, 0);
  dv_frame();
  CHECK(dv_status_is(4, 1, 0, 1, 320, 1));
  // Frame 3: flush the queue; the playing buffer goes on at its position.
  dv_dirty(DV_CONFIG(dv_area(), 4), DV_FLUSH);
  dv_frame();
  CHECK(dv_status_is(4, 1, 0, 1, 480, 1));
  // Frame 4: 480 + 160 passes the playing buffer's 500 samples. Both queued buffers are gone,
  // so the input reports completion instead of moving on to id 2 or id 3.
  dv_frame();
  CHECK(dv_status_is(4, 0, 1, 1, 0, 0));
  // Frame 5: input 5 plays 400 samples (id 10) with a queued buffer id 11.
  dv_start(5, 400, 10, 0, DV_F32_1, 1);
  dv_queue(5, 0, 100, 11, 0);
  dv_frame();
  CHECK(dv_status_is(5, 1, 0, 1, 160, 10));
  // Frame 6: flush and a new embedded buffer (300 samples, id 12) in one dirty word play the
  // new buffer from its start; the old queued buffer is gone too.
  dv_start(5, 300, 12, 0, DV_F32_1, 1);
  dv_dirty(DV_CONFIG(dv_area(), 5), DV_FLUSH);
  dv_frame();
  CHECK(dv_status_is(5, 1, 0, 1, 160, 12));
  PASS("dsp_voice_flush");
}
