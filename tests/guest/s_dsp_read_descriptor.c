// expect-stop: ReadPipeIfPossible channel 2 peer 0 size 0x2 descriptor 0x00008003
#include "dsp_edge_test.h"
void test_main(void) {   // a static buffer descriptor that is not (size << 14) | 2
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  uint16_t count = 0;
  dsp_read_raw(dsp, 2, 0, 2, (2u << 14) | 3, (uint32_t)&count);
  PASS("s_dsp_read_descriptor");   // reaching this line is the failure
}
