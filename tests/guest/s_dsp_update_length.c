// expect-stop: DSP input 6: buffer at physical 0x202ffe00 of 400 samples is not in guest memory
#include "dsp_mix_test.h"
// Bit 3 can lengthen the playing buffer's sample count. The mixer checks the new whole range
// before the next sample, as at a buffer start, and stops by name rather than reading past the
// linear mapping. A PCM16 buffer at the end of the 0x300000-byte linear memory: 200 samples
// fit in the 0x200 bytes from physical 0x202ffe00 to 0x20300000, 400 do not. The buffer and
// status fields are 3dbrew "DSP Memory Region".
void test_main(void) {
  dv_setup();
  dm_start(6, 0x202FFE00u, 200, DM_PCM16, 0, 0, 0, 0, DV_F32_1);
  dv_frame();
  CHECK(dv_status_is(6, 1, 0, 1, 160, 1));
  volatile uint8_t* c = DV_CONFIG(dv_area(), 6);
  dv_w32s(c + 176, 400);
  dv_w16(c + 188, 0);
  dv_w16(c + 190, 1);
  dv_dirty(c, DV_UPDATE);
  dv_frame();
  PASS("dsp_update_length");
}
