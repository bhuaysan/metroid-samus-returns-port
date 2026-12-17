// expect-stop: WriteProcessPipe channel 3 size 4 descriptor 0x00010402
#include "dsp_test.h"
void test_main(void) {   // channel 3 (BINARY): only channel 2 is answered
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 3, 0);
  PASS("s_dsp_pipe_channel");   // reaching this line is the failure
}
