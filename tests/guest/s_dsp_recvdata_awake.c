// expect-stop: RecvData register 0
#include "dsp_test.h"
void test_main(void) {   // RecvData has a value only after a sleep request
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);                          // started, not asleep
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u; cmd[1] = 0;
  dsp_send(dsp);
  PASS("s_dsp_recvdata_awake");   // reaching this line is the failure
}
