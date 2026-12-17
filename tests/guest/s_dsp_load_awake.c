// expect-stop: LoadComponent twice
#include "dsp_test.h"
void test_main(void) {   // a reload is answered only while the DSP sleeps
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_write_pipe(dsp, 2, 3);                          // sleep
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u; cmd[1] = 0;
  dsp_send(dsp);                                      // RecvData: the sleep's 1
  cmd[0] = 0x00120000u;
  dsp_send(dsp);                                      // UnloadComponent
  dsp_write_pipe(dsp, 2, 2);                          // awake again, not reloaded
  static uint8_t component[0x40] __attribute__((aligned(8)));
  cmd[0] = 0x001100C2u; cmd[1] = sizeof component; cmd[2] = 0xFF; cmd[3] = 0xFF;
  cmd[4] = (sizeof component << 4) | 0xA; cmd[5] = (uint32_t)component;
  dsp_send(dsp);                                      // a running DSP: must stop
  PASS("s_dsp_load_awake");   // reaching this line is the failure
}
