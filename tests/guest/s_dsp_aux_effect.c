// expect-stop: DSP aux 0 effect block byte 2 is 0x01 (the DSP's effects are not made)
#include "dsp_mix_test.h"
// The effect block of aux bus 0 (structure 5 +84, 52 bytes, dirty bit 12; ipc_dsp.cpp's
// ASSUMPTION) may carry only its mask (+0, +1) as anything but 0: the field at +2, which the
// game sends as 0, is 1 here, so it stops by name at byte 2 (runtime/hle/ipc_dsp.cpp,
// dsp_config_apply).
void test_main(void) {
  dv_setup();
  volatile uint8_t* c5 = DV_CONFIG5(dv_area());
  dv_w16(c5 + 84, 1);
  dv_w16(c5 + 86, 1);
  dv_dirty(c5, 1u << 12);
  dv_frame();
  PASS("dsp_aux_effect");
}
