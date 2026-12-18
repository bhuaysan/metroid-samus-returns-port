#include "dsp_mix_test.h"

// The mixer on a DSP ADPCM voice. Input 2 plays a tone our own encoder made
// (tests/guest/dsp_mix.py; the decode rule is ipc_dsp.cpp's ASSUMPTION) with our own eight
// coefficient pairs: 1000 samples in the embedded buffer, then 210 looping ones in a queued
// buffer whose ADPCM data carries the history the first one ends with. Rate 1.25, gains left
// 0.75, right 0.5. tests/guest/run.sh compares the --audio-out file with dsp_mix.py's model
// (model_adpcm) of these 10 frames.
void test_main(void) {
  dv_setup();
  dm_copy(0x30002000u, kAdpcm1, sizeof kAdpcm1);
  dm_copy(0x30003000u, kAdpcm2, sizeof kAdpcm2);
  // The coefficients (structure 4, dirty bit 2).
  volatile uint8_t* co = DV_COEFF(dv_area(), 2);
  for (uint32_t k = 0; k < 16; ++k) dv_w16(co + 2 * k, (uint16_t)kCoefs[k]);
  dm_start(2, 0x20002000u, ADPCM1_SAMPLES, DM_ADPCM, 1, ADPCM1_HEADER, 0, 0, DM_F32_125);
  volatile uint8_t* c = DV_CONFIG(dv_area(), 2);
  dv_dirty(c, DV_COEFFS);
  static const uint32_t g[12] = {DM_F32_THREEQ, DV_F32_HALF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  dm_gains(c, g);
  // The queued buffer (+76): slot 0, id 2, looping, ADPCM data given (+14).
  volatile uint8_t* b = c + 76;
  dv_w32s(b, 0x20003000u);
  dv_w32s(b + 4, ADPCM2_SAMPLES);
  b[8] = ADPCM2_HEADER;
  b[9] = 0;
  dv_w16(b + 10, (uint16_t)ADPCM2_HIST1);
  dv_w16(b + 12, (uint16_t)ADPCM2_HIST2);
  b[14] = 1;
  b[15] = 1;
  dv_w16(b + 16, 2);
  dv_w16(c + 74, 1);
  dv_dirty(c, DV_QUEUE);
  for (uint32_t f = 1; f <= 10; ++f) dv_frame();
  // 10 x 200 = 2000 = 1000 + 4 x 210 + 160: the loop buffer plays, at 160.
  CHECK(dv_status_is(2, 1, 0, 1, 160, 2));
  PASS("dsp_mix_adpcm");
}
