// expect-stop: WriteProcessPipe first halfword 0x3
#include "dsp_test.h"
void test_main(void) {   // a sleep request to a sleeping DSP stops
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_write_pipe(dsp, 2, 3);                          // sleep
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u; cmd[1] = 0;
  dsp_send(dsp);                                      // RecvData: the sleep's 1
  dsp_write_pipe(dsp, 2, 3);                          // asleep already
  PASS("s_dsp_sleep_twice");   // reaching this line is the failure
}
