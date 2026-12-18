// expect-stop: DSP aux 1 volume -1
#include "dsp_mix_test.h"
// An aux bus's volume (structure 5 +8, +12, dirty bits 24, 25; ipc_dsp.cpp's ASSUMPTION) below 0
// stops by name, as the master volume does (runtime/hle/ipc_dsp.cpp, dsp_config_apply). Bus 1:
// +12 = -1.0f under bit 25.
void test_main(void) {
  dv_setup();
  volatile uint8_t* c5 = DV_CONFIG5(dv_area());
  dv_w32(c5 + 12, 0xBF800000u);
  dv_dirty(c5, 1u << 25);
  dv_frame();
  PASS("dsp_aux_volume");
}
