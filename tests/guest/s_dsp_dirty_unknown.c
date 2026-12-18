// expect-stop: DSP input 3: dirty flags 0x00000001 name no field the game's setters write
#include "dsp_voice_test.h"
// A dirty flag that none of ipc_dsp.cpp's masks name names no field the DSP could apply; it
// stops by name instead of being ignored.
void test_main(void) {
  dv_setup();
  dv_start(3, 1000, 7, 0, DV_F32_1, 2);
  dv_dirty(DV_CONFIG(dv_area(), 3), 1u);
  dv_frame();
  PASS("dsp_dirty_unknown");
}
