// expect-stop: UnloadComponent while the DSP is not asleep
#include "dsp_test.h"
void test_main(void) {   // only one unload after the sleep is answered
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_write_pipe(dsp, 2, 3);                          // sleep
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u; cmd[1] = 0;
  dsp_send(dsp);                                      // RecvData: the sleep's 1
  cmd[0] = 0x00120000u;
  if (dsp_send(dsp) != 0 || cmd[1] != 0) return;      // the first unload is answered
  cmd[0] = 0x00120000u;
  dsp_send(dsp);                                      // not loaded any more: must stop
  PASS("s_dsp_unload_twice");   // reaching this line is the failure
}
