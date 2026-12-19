#include "dsp_mix_test.h"

// The voice filters (3dbrew "DSP Memory Region": +58 the enable bits, +60 the simple filter,
// b0 and -a1 in s1.15, +64 the biquad, -a2, -a1, b2, b1, b0 in s2.14; the dirty masks are
// ipc_dsp.cpp's ASSUMPTION). Our own filters (tests/guest/dsp_mix.py): a one-pole low-pass
// y = 0.25 x + 0.75 y[n-1], a biquad notch at a period of 8 samples. Input 0 is heard on the
// left only, input 1 on the right only, both at rate 1.0:
// - frames 1-6: input 0 the 64-sample sine through the simple filter, input 1 the 8-sample sine
//   through the biquad;
// - frames 7-10: both start again on an impulse (a new embedded buffer), the filters kept;
// - frames 11-14: both start again on their sines, input 0 with both filters, input 1 with none.
// tests/guest/run.sh checks the --audio-out file against the response of the assumed difference
// equations (amplitude through |H|, impulse response) and against dsp_mix.py's model
// (model_filter) of these frames.
#define DM_SIMPLE (1u << 23)
#define DM_BIQUAD (1u << 24)

static void simple(uint32_t i, uint16_t enable) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w16(c + 58, enable);
  dv_w16(c + 60, (uint16_t)kSimpleFilter[0]);
  dv_w16(c + 62, (uint16_t)kSimpleFilter[1]);
  dv_dirty(c, DV_FILTER | DM_SIMPLE);
}
static void biquad(uint32_t i, uint16_t enable) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w16(c + 58, enable);
  for (uint32_t k = 0; k < 5; ++k) dv_w16(c + 64 + 2 * k, (uint16_t)kBiquadFilter[k]);
  dv_dirty(c, DV_FILTER | DM_BIQUAD);
}
static void enable(uint32_t i, uint16_t bits) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w16(c + 58, bits);
  dv_dirty(c, DV_FILTER);
}

void test_main(void) {
  dv_setup();
  dm_copy(0x30000000u, kSine16, sizeof kSine16);
  dm_copy(0x30001000u, kSine8, sizeof kSine8);
  dm_copy(0x30002000u, kImpulse16, sizeof kImpulse16);
  dm_start(0, 0x20000000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
  static const uint32_t g0[12] = {DV_F32_1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  dm_gains(DV_CONFIG(dv_area(), 0), g0);
  simple(0, 1);
  dm_start(1, 0x20001000u, 8, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
  static const uint32_t g1[12] = {0, DV_F32_1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  dm_gains(DV_CONFIG(dv_area(), 1), g1);
  biquad(1, 2);
  for (uint32_t f = 1; f <= 14; ++f) {
    if (f == 7) {
      dm_start(0, 0x20002000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
      dm_start(1, 0x20002000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
    }
    if (f == 11) {
      dm_start(0, 0x20000000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
      biquad(0, 3);
      dm_start(1, 0x20001000u, 8, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
      enable(1, 0);
    }
    dv_frame();
  }
  // 4 x 160 = 640 = 10 x 64 and 80 x 8: both at sample 0 of their sines.
  CHECK(dv_status_is(0, 1, 0, 1, 0, 1));
  CHECK(dv_status_is(1, 1, 0, 1, 0, 1));
  PASS("dsp_mix_filter");
}
