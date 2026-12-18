#include "dsp_mix_test.h"

// The mixer on two PCM voices. Input 0 plays a looping PCM16 sine (64 samples) at rate 1.0 with
// gains left 0.5, right 0.25, its format with bit 4 (which ipc_dsp.cpp's ASSUMPTION mixes as if
// clear); input 1 a looping PCM8 square (100 samples) at rate 0.75, so its samples are
// interpolated, with gains Left A 0.25 and Right B 0.5 (left = A + B). Both also carry gains
// in mixes 1 and 2, which do not reach the output. From frame 6 on the master volume is 4.0 and
// the sum saturates. tests/guest/run.sh compares the --audio-out file with
// tests/guest/dsp_mix.py's model (model_pcm) of these 8 frames.
void test_main(void) {
  dv_setup();
  dm_copy(0x30000000u, kSine16, sizeof kSine16);
  dm_copy(0x30001000u, kSquare8, sizeof kSquare8);
  dm_start(0, 0x20000000u, 64, DM_PCM16 | DM_FRONT_BYPASS, 2, 0, 0, 0, DV_F32_1);
  static const uint32_t g0[12] = {DV_F32_HALF, DM_F32_QUARTER, 0, 0, 0, 0,
                                  0,           0,              DV_F32_1, DV_F32_1, 0, 0};
  dm_gains(DV_CONFIG(dv_area(), 0), g0);
  dm_start(1, 0x20001000u, 100, DM_PCM8, 2, 0, 0, 0, DM_F32_THREEQ);
  static const uint32_t g1[12] = {DM_F32_QUARTER, 0, 0, DV_F32_HALF, DV_F32_1, DV_F32_1,
                                  0,              0, 0, 0,           0,        0};
  dm_gains(DV_CONFIG(dv_area(), 1), g1);
  for (uint32_t f = 1; f <= 8; ++f) {
    if (f == 6) dv_master(dv_area(), DM_F32_4);
    dv_frame();
  }
  // The voice protocol still reports: 8 x 160 = 1280 = 20 x 64 (input 0 at 0); 8 x 120 = 960 =
  // 9 x 100 + 60 (input 1).
  CHECK(dv_status_is(0, 1, 0, 1, 0, 1));
  CHECK(dv_status_is(1, 1, 0, 1, 60, 1));
  PASS("dsp_mix_pcm");
}
