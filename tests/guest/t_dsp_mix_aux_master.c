#include "dsp_mix_test.h"

// The returned aux bus is added before the master volume (runtime/hle/ipc_dsp.cpp,
// dsp_aux_frame's ASSUMPTION), and its channels fold left = 0 + 2, right = 1 + 3.
// t_dsp_mix_aux runs at master volume 1.0, where before and after cannot be told apart. Here the
// master volume is 0.5, bus 0 is enabled with volume 0.75 and no input plays. After frame 1 the
// program puts its "effect output" (channels 20000, -30000, 20000, 0 in every sample) into
// structure 8 of the area frame 2 reads; frame 2's output is then left (20000 + 20000) x 0.75
// x 0.5 = 15000, right -30000 x 0.75 x 0.5 = -11250 (after the master volume it would be 30000,
// -22500). tests/guest/run.sh compares the --audio-out file with dsp_mix.py's model_aux_master.
#define AUX_W(area, bus, ch, k) ((volatile uint8_t*)((area) + 0x29E0u + 4u * (640u * (bus) + 160u * (ch) + (k))))

void test_main(void) {
  dv_setup();
  volatile uint8_t* c5 = DV_CONFIG5(dv_area());
  dv_w32(c5 + 4, DV_F32_HALF);
  dv_w16(c5 + 40, 1);
  dv_w32(c5 + 8, DM_F32_THREEQ);
  dv_dirty(c5, DV_MASTER | (1u << 8) | (1u << 24));
  dv_frame();   // frame 1: nothing returned yet, the (silent) bus goes to the other area
  const uint32_t a = dv_area();
  for (uint32_t k = 0; k < 160; ++k) {
    CHECK(dv_r32(AUX_W(a, 0, 0, k)) == 0);
    dv_w32(AUX_W(a, 0, 0, k), 20000);
    dv_w32(AUX_W(a, 0, 1, k), (uint32_t)-30000);
    dv_w32(AUX_W(a, 0, 2, k), 20000);
    dv_w32(AUX_W(a, 0, 3, k), 0);
  }
  dv_frame();   // frame 2: returns them by 0.75, then the master volume 0.5
  PASS("dsp_mix_aux_master");
}
