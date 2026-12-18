// expect-stop: DSP input 1: filter enable 0x4 (the page names bits 0 and 1 only)
#include "dsp_mix_test.h"
// The filter enable at +58 (dirty bit 22) with a bit 3dbrew "DSP Memory Region" does not name
// ("bit[0]: Simple Filter enabled, bit[1]: Biquadratic Filter enabled") on a playing input stops
// by name. Bits 0 and 1 are applied (t_dsp_mix_filter).
void test_main(void) {
  dv_setup();
  dm_start(1, 0x20000000u, 64, DM_PCM16, 0, 0, 0, 0, DV_F32_1);
  volatile uint8_t* c = DV_CONFIG(dv_area(), 1);
  dv_w16(c + 58, 4);
  dv_dirty(c, DV_FILTER);
  dv_frame();
  PASS("dsp_mix_filter");
}
