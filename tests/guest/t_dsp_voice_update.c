#include "dsp_voice_test.h"

// Bit 3, "update the playing buffer": when +0xBE equals the playing buffer's id, the playing
// buffer takes the new sample count (+0xB0) and looping flag (+0xBC bit 1); another id changes
// nothing. The masks and these rules are ipc_dsp.cpp's ASSUMPTION. Synthetic buffers; the buffer
// and status fields are 3dbrew "DSP Memory Region".
static inline void dv_update(uint32_t i, uint32_t samples, uint16_t id, int looping) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w32s(c + 176, samples);
  dv_w16(c + 188, looping ? 2 : 0);
  dv_w16(c + 190, id);
  dv_dirty(c, DV_UPDATE);
}

void test_main(void) {
  dv_setup();
  // Frame 1: input 4 plays 1000 samples (id 7), input 5 1000 samples (id 8).
  dv_start(4, 1000, 7, 0, DV_F32_1, 1);
  dv_start(5, 1000, 8, 0, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(4, 1, 0, 1, 160, 7));
  CHECK(dv_status_is(5, 1, 0, 1, 160, 8));
  // Frame 2: input 4 gets a count below its current play position (100 < 160), which ends it at
  // once; input 5 gets a shorter count still ahead of it (200), which ends it at that count.
  dv_update(4, 100, 7, 0);
  dv_update(5, 200, 8, 0);
  dv_frame();
  CHECK(dv_status_is(4, 0, 0, 1, 0, 7));
  CHECK(dv_status_is(5, 0, 0, 1, 0, 8));
  // Frame 3: input 6 is a looping embedded buffer of 200 samples (id 5).
  dv_start(6, 200, 5, 1, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(6, 1, 0, 1, 160, 5));
  // Frame 4: clearing the looping flag with the same count and id ends it at 200 instead of
  // looping (160 + 160 = 320 = 200 + 120 would still play).
  dv_update(6, 200, 5, 0);
  dv_frame();
  CHECK(dv_status_is(6, 0, 0, 1, 0, 5));
  // Frame 5: input 7 plays 1000 samples (id 20), not looping.
  dv_start(7, 1000, 20, 0, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(7, 1, 0, 1, 160, 20));
  // Frame 6: bit 3 with another id (21, 100 samples, looping) changes nothing: input 7 still
  // plays id 20 with its 1000 samples at 320.
  dv_update(7, 100, 21, 1);
  dv_frame();
  CHECK(dv_status_is(7, 1, 0, 1, 320, 20));
  // Frame 7: input 8 is a looping buffer of 1000 samples (id 30).
  dv_start(8, 1000, 30, 1, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(8, 1, 0, 1, 160, 30));
  // Frame 8: a count at or below the play position ends it at once, even with looping still set;
  // otherwise it would wrap at the new count instead of ending.
  dv_update(8, 100, 30, 1);
  dv_frame();
  CHECK(dv_status_is(8, 0, 0, 1, 0, 30));
  // Frame 9: input 9 plays 200 samples, id 50, not looping.
  dv_start(9, 200, 50, 0, DV_F32_1, 1);
  dv_frame();
  CHECK(dv_status_is(9, 1, 0, 1, 160, 50));
  // Frame 10: lengthening the count to 400 with the same id keeps it playing at 320 instead of
  // ending at its old 200 samples.
  dv_update(9, 400, 50, 0);
  dv_frame();
  CHECK(dv_status_is(9, 1, 0, 1, 320, 50));
  // Frame 11: input 10 plays 1000 samples, id 60, looping, with a queued buffer of 300 samples,
  // id 61.
  dv_start(10, 1000, 60, 1, DV_F32_1, 1);
  dv_queue(10, 0, 300, 61, 0);
  dv_frame();
  CHECK(dv_status_is(10, 1, 0, 1, 160, 60));
  // Frame 12: shortening the playing buffer below its play position ends it at once without
  // looping; the pending queued buffer follows from sample 0 and sets the buffer-id flag.
  dv_update(10, 100, 60, 1);
  dv_frame();
  CHECK(dv_status_is(10, 1, 1, 1, 160, 61));
  PASS("dsp_voice_update");
}
