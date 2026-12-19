// expect-stop: DSP aux 1 front bypass 1 (no page says what it does)
#include "dsp_mix_test.h"
// A front bypass of an aux bus (structure 5 +36, +38, dirty bits 6, 7; ipc_dsp.cpp's ASSUMPTION)
// other than 0 has no saved page that says what it does: it stops by name
// (runtime/hle/ipc_dsp.cpp, dsp_config_apply). Bus 1: +38 = 1 under bit 7.
void test_main(void) {
  dv_setup();
  volatile uint8_t* c5 = DV_CONFIG5(dv_area());
  dv_w16(c5 + 38, 1);
  dv_dirty(c5, 1u << 7);
  dv_frame();
  PASS("dsp_aux_bypass");
}
