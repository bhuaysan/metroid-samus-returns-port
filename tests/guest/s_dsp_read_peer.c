// expect-stop: ReadPipeIfPossible channel 2 peer 1 size 0x2 descriptor 0x00008002
#include "dsp_edge_test.h"
void test_main(void) {   // peer 1 (to DSP) with everything else as the request requires
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  uint16_t count = 0;
  dsp_read_raw(dsp, 2, 1, 2, (2u << 14) | 2, (uint32_t)&count);
  PASS("s_dsp_read_peer");   // reaching this line is the failure
}
