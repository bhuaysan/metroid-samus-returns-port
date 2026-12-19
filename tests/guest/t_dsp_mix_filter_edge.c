#include "dsp_mix_test.h"

// What t_dsp_mix_filter leaves open about the voice filters (3dbrew "DSP Memory Region": +58
// the enable bits, +60 the simple filter, b0 and -a1 in s1.15, +64 the biquad, -a2, -a1, b2,
// b1, b0 in s2.14; the dirty masks are ipc_dsp.cpp's ASSUMPTION). Input 0 is heard on the left
// only at gain 1.0, input 1 on the right only at gain 0.25 (so a filter's s16 saturation is not
// hidden by the output's):
// - input 0: the 64-sample sine at rate 0.5 through the low-pass 0.25 / (1 - 0.75 z^-1);
//   frames 1-8 filtered, frame 9 the filter disabled, frame 10 enabled again without a new
//   buffer (the histories are kept);
// - input 1, frames 1-4: the impulse through a biquad whose b0, b1 and b2 all differ (b0 1.5,
//   b1 0.75, b2 -0.5, a1 -0.5, a2 0.25), so the page's field order is pinned;
// - input 1, frames 5-10: a new embedded buffer, the sine at rate 1.0 through a simple filter of
//   gain 2 at 0 Hz (b0 32767, -a1 16384): its output saturates at s16 before the gain.
// tests/guest/run.sh checks the --audio-out file against the response of the assumed difference
// equations (dsp_mix.py filter_edge_response) and against dsp_mix.py's model
// (model_filter_edge).
#define DM_SIMPLE (1u << 23)
#define DM_BIQUAD (1u << 24)

static void simple(uint32_t i, uint16_t enable, const int16_t* f) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w16(c + 58, enable);
  dv_w16(c + 60, (uint16_t)f[0]);
  dv_w16(c + 62, (uint16_t)f[1]);
  dv_dirty(c, DV_FILTER | DM_SIMPLE);
}
static void biquad(uint32_t i, uint16_t enable, const int16_t* f) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w16(c + 58, enable);
  for (uint32_t k = 0; k < 5; ++k) dv_w16(c + 64 + 2 * k, (uint16_t)f[k]);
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
  dm_copy(0x30002000u, kImpulse16, sizeof kImpulse16);
  dm_start(0, 0x20000000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_HALF);
  static const uint32_t g0[12] = {DV_F32_1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  dm_gains(DV_CONFIG(dv_area(), 0), g0);
  simple(0, 1, kSimpleFilter);
  dm_start(1, 0x20002000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
  static const uint32_t g1[12] = {0, DM_F32_QUARTER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  dm_gains(DV_CONFIG(dv_area(), 1), g1);
  biquad(1, 2, kBiquadOrder);
  for (uint32_t f = 1; f <= 10; ++f) {
    if (f == 5) {
      dm_start(1, 0x20000000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
      simple(1, 1, kSimpleHot);
    }
    if (f == 9) enable(0, 0);
    if (f == 10) enable(0, 1);
    dv_frame();
  }
  // Input 0: 10 x 80 = 800 samples, 32 into its 64-sample sine; input 1: 6 x 160 = 15 x 64.
  CHECK(dv_status_is(0, 1, 0, 1, 32, 1));
  CHECK(dv_status_is(1, 1, 0, 1, 0, 1));
  PASS("dsp_mix_filter_edge");
}
