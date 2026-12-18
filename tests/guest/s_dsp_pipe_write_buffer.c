// expect-stop: WriteProcessPipe buffer 0x00000010
#include "dsp_edge_test.h"
void test_main(void) {   // channel, size and descriptor are right; the buffer is outside guest memory
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000D0082u; cmd[1] = 2; cmd[2] = 4; cmd[3] = (4u << 14) | 0x402; cmd[4] = 0x10;
  dsp_send(dsp);
  PASS("s_dsp_pipe_write_buffer");   // reaching this line is the failure
}
