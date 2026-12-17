#include "dsp_test.h"
// The wake-up queues the whole pipe-2 answer again. The start-up's answer (the count 15 and the
// 15 structure addresses, 32 bytes) is read in full first, so what the reader gets after the
// wake-up (state 2) can only come from the wake-up.
static uint16_t pipe[16];
static uint32_t read_pipe(uint32_t dsp) {             // ReadPipeIfPossible, channel 2, 32 bytes
  for (int i = 0; i < 16; ++i) pipe[i] = 0;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001000C0u; cmd[1] = 2; cmd[2] = 0; cmd[3] = sizeof pipe;
  cmd[0x40] = ((uint32_t)sizeof pipe << 14) | 2; cmd[0x41] = (uint32_t)pipe;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0);
  return cmd[2];
}
static void recv(uint32_t dsp, uint32_t command) {    // RecvDataIsReady / RecvData, register 0
  uint32_t* cmd = t_cmd();
  cmd[0] = command; cmd[1] = 0;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0 && cmd[2] == 1);
}
void test_main(void) {
  uint32_t ev = 0;
  const uint32_t dsp = dsp_ready(&ev);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP
  dsp_set_semaphore(dsp, 0x4000);
  CHECK(read_pipe(dsp) == 32 && pipe[0] == 15 && pipe[1] == 0x8000 && pipe[15] == 0xBB30);
  CHECK(read_pipe(dsp) == 0);                         // all of it read
  dsp_write_pipe(dsp, 2, 3);                          // sleep
  recv(dsp, 0x00020040u);
  recv(dsp, 0x00010040u);
  CHECK(read_pipe(dsp) == 0);                         // asleep: nothing new on the pipe
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00150082u; cmd[1] = 2; cmd[2] = 2; cmd[3] = 0; cmd[4] = 0;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0);           // unregister
  cmd[0] = 0x00120000u;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0);           // UnloadComponent
  static uint8_t component[0x40] __attribute__((aligned(8)));
  cmd[0] = 0x001100C2u; cmd[1] = sizeof component; cmd[2] = 0xFF; cmd[3] = 0xFF;
  cmd[4] = (sizeof component << 4) | 0xA; cmd[5] = (uint32_t)component;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0 && cmd[2] == 1);
  struct Regs e = {{0, 1, 0, 0, 0, 0}};               // CreateEvent, STICKY
  svc_call(0x17, &e);
  cmd[0] = 0x00150082u; cmd[1] = 2; cmd[2] = 2; cmd[3] = 0; cmd[4] = e.r[1];
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0);
  dsp_write_pipe(dsp, 2, 2);                          // wake
  dsp_set_semaphore(dsp, 0x4000);
  CHECK(read_pipe(dsp) == 32 && pipe[0] == 15 && pipe[1] == 0x8000 && pipe[15] == 0xBB30);
  PASS("dsp_wake_pipe");
}
