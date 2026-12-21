// expect-stop: DSP input 3: dirty flags 0x00000020 name no field the game's setters write
#include "dsp_voice_test.h"
// Dirty bit 5 is not one of the fields ipc_dsp.cpp knows; it stops by name instead of being
// ignored.
void test_main(void) {
  dv_setup();
  dv_start(3, 1000, 7, 0, DV_F32_1, 2);
  dv_dirty(DV_CONFIG(dv_area(), 3), 1u << 5);
  dv_frame();
  PASS("dsp_dirty_bit5");
}
