// expect-stop: DSP input 2: embedded-buffer dirty flags 0x00200000, not both
#include "dsp_voice_test.h"
// The embedded-buffer dirty flags must be set together (ipc_dsp.cpp's ASSUMPTION); one of them
// alone stops by name.
void test_main(void) {
  dv_setup();
  volatile uint8_t* c = DV_CONFIG(dv_area(), 2);
  dv_w32s(c + 176, 100);
  dv_dirty(c, 1u << 21);
  dv_frame();
  PASS("dsp_embedded_half");
}
