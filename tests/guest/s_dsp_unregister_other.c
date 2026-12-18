// expect-stop: RegisterInterruptEvents interrupt 0 channel 2 handle 0x00000000
#include "dsp_test.h"
void test_main(void) {   // handle 0 unregisters interrupt 2, channel 2 only
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00150082u; cmd[1] = 0; cmd[2] = 2; cmd[3] = 0; cmd[4] = 0;
  dsp_send(dsp);
  PASS("s_dsp_unregister_other");   // reaching this line is the failure
}
