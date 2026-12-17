// expect-stop: RecvDataIsReady with no reply of the DSP to come
#include "dsp_test.h"
void test_main(void) {   // reply register 0 holds a value only after a sleep request
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);                          // started, not asleep
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020040u; cmd[1] = 0;
  dsp_send(dsp);
  PASS("s_dsp_recv_awake");   // reaching this line is the failure
}
