#include "dsp_voice_test.h"

// A voice's buffers follow each other in time without samples being made: at a buffer's end a
// looping buffer starts over, else the queued buffer with the next id plays and the status flags
// it ("set to 1 when buffer (after the first) starts playing"), else the input ends and its
// status reports a change to id zero once (#345). Synthetic buffers. The status layout
// follows 3dbrew "DSP Memory Region".
void test_main(void) {
  dv_setup();
  // Frame 1: input 4 - 200 samples (id 1), then a looping queued buffer of 1000 (id 2);
  // input 5 - 300 samples (id 9), nothing queued.
  dv_start(4, 200, 1, 0, DV_F32_1, 1);
  dv_queue(4, 0, 1000, 2, 1);
  dv_start(5, 300, 9, 0, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(4, 1, 0, 1, 160, 1));
  CHECK(dv_status_is(5, 1, 0, 1, 160, 9));
  CHECK(dv_r16(DV_CONFIG(DV_AREA1, 4) + 74) == 0);    // the queue's bitmap is cleared too
  // Frame 2: input 4 moves on to id 2 (40 samples into it); input 5 ends.
  dv_frame();
  CHECK(dv_status_is(4, 1, 1, 1, 120, 2));
  CHECK(dv_status_is(5, 0, 1, 1, 0, 0));
  // Frame 3: the flag is for the frame the buffer started in only. Input 6: a looping
  // embedded buffer of 100 samples (id 5).
  dv_start(6, 100, 5, 1, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(5, 0, 0, 1, 0, 0));
  CHECK(dv_status_is(4, 1, 0, 1, 280, 2));
  CHECK(dv_status_is(6, 1, 0, 1, 60, 5));
  // Frame 4: input 6 loops (60 + 160 = 220 = 2 * 100 + 20), input 4's queued buffer too.
  dv_frame();
  CHECK(dv_status_is(6, 1, 0, 1, 20, 5));
  CHECK(dv_status_is(4, 1, 0, 1, 440, 2));
  // Frame 5: input 7 - 100 samples (id 10); slot 0 holds id 12 with 200 samples, slot 1 id 11
  // with 50: the ids decide the order, not the slots. 160 = 100 + 50 + 10: two buffers end in
  // one frame.
  dv_start(7, 100, 10, 0, DV_F32_1, 1);
  dv_queue(7, 0, 200, 12, 0);
  dv_queue(7, 1, 50, 11, 0);
  dv_frame();
  CHECK(dv_status_is(7, 1, 1, 1, 10, 12));
  dv_frame();
  CHECK(dv_status_is(7, 1, 0, 1, 170, 12));
  dv_frame();                                         // 330 > 200: the list has ended
  CHECK(dv_status_is(7, 0, 1, 1, 0, 0));
  // A new embedded buffer starts a new list: a queued buffer not yet played does not follow it.
  dv_start(8, 1000, 30, 0, DV_F32_1, 1);
  dv_queue(8, 0, 100, 31, 0);
  dv_frame();
  CHECK(dv_status_is(8, 1, 0, 1, 160, 30));
  dv_start(8, 100, 40, 0, DV_F32_1, 2);
  dv_frame();                                         // 160 > 100: input 8 ends
  CHECK(dv_status_is(8, 0, 1, 2, 0, 0));
  // Reuse a completed voice. A buffer ending exactly on the frame boundary must also
  // report completion, with no second notification while the voice remains idle.
  dv_start(8, 320, 41, 0, DV_F32_1, 3);
  dv_frame();
  CHECK(dv_status_is(8, 1, 0, 3, 160, 41));
  dv_frame();
  CHECK(dv_status_is(8, 0, 1, 3, 0, 0));
  dv_frame();
  CHECK(dv_status_is(8, 0, 0, 3, 0, 0));
  PASS("dsp_voice_queue");
}
