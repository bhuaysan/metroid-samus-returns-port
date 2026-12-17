// expect-stop: UnloadComponent while the DSP is not asleep
#include "dsp_test.h"
void test_main(void) {   // only the unload after the sleep request is answered
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);                          // started, running
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00120000u;
  dsp_send(dsp);
  PASS("s_dsp_unload_awake");   // reaching this line is the failure
}
