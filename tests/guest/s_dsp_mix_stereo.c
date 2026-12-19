// expect-stop: DSP input 0: buffer format 0x0006 (only mono PCM8, PCM16 and ADPCM are mixed)
#include "dsp_mix_test.h"
// A stereo buffer (format bits 0-1 = 2, 3dbrew "DSP Memory Region") is not mixed: the mixer
// supports mono PCM8, PCM16 and ADPCM and stops by name otherwise.
void test_main(void) {
  dv_setup();
  dm_start(0, 0x20000000u, 64, 6, 0, 0, 0, 0, DV_F32_1);   // stereo PCM16
  dv_frame();
  PASS("dsp_mix_stereo");
}
