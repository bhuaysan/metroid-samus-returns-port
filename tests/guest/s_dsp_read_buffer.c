// expect-stop: ReadPipeIfPossible buffer 0x00000010+0x2
#include "dsp_edge_test.h"
void test_main(void) {   // a destination outside guest memory
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_read_raw(dsp, 2, 0, 2, (2u << 14) | 2, 0x10);
  PASS("s_dsp_read_buffer");   // reaching this line is the failure
}
