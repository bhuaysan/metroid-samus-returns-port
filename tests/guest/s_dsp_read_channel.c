// expect-stop: ReadPipeIfPossible channel 3 peer 0 size 0x2 descriptor 0x00008002
#include "dsp_edge_test.h"
void test_main(void) {   // channel 3 (BINARY): only channel 2 is read
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  uint16_t count = 0;
  dsp_read_raw(dsp, 3, 0, 2, (2u << 14) | 2, (uint32_t)&count);
  PASS("s_dsp_read_channel");   // reaching this line is the failure
}
