// expect-stop: DSP input 0: mix-2 gain 3 is nan
#include "dsp_mix_test.h"
// With aux bus 1 enabled, a playing input's mix-2 gains (gains 8-11) feed it; one that is NaN
// stops by name (runtime/hle/ipc_dsp.cpp, dsp_input_play). The buffer is the zero-filled linear
// memory: silence, but a voice that plays.
void test_main(void) {
  dv_setup();
  dm_start(0, 0x20000000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
  static const uint32_t g[12] = {DV_F32_1, DV_F32_1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x7FC00000u};
  dm_gains(DV_CONFIG(dv_area(), 0), g);
  volatile uint8_t* c5 = DV_CONFIG5(dv_area());
  dv_w16(c5 + 42, 1);
  dv_dirty(c5, 1u << 9);
  dv_frame();
  PASS("dsp_aux_gain");
}
