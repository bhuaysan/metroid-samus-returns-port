#include "dsp_test.h"
// The DSP's sleep and wake-up (ipc_dsp.cpp, WriteProcessPipe). Pipe state 3 puts a started DSP to
// sleep: its interrupt event is signalled once, at the request, reply register 0 holds 1
// (RecvDataIsReady, RecvData), and no audio frame is raised until it is woken. The game then
// unregisters the event, unloads the component, and waking loads it again, registers a new event
// and writes state 2: the structure addresses go on pipe 2 again and the next SetSemaphore
// 0x4000 signals the event; audio frames go on from the first grid point after that. Audio frame
// k is at ceil(k * 268111856 * 20 / 4091) ticks: 1310740, 2621480, 3932220, ... (t_dsp_frame_sleep);
// 10 ms is 2681119 ticks, so a 10 ms sleep of main always sees two frames while the DSP runs.
static volatile uint32_t snd_event, snd_wakes;
static uint64_t snd_stack[256];
static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static void sleep_ms(uint32_t ms) {
  struct Regs s = {{ms * 1000000u, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);
}
static void snd_thread(uint32_t arg) {                 // the game's sound thread, in small
  (void)arg;
  for (;;) {
    uint32_t h = snd_event;
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);                               // WaitSynchronizationN, no timeout
    struct Regs c = {{h, 0, 0, 0, 0, 0}};
    svc_call(0x19, &c);                               // ClearEvent: STICKY
    snd_wakes = snd_wakes + 1;
  }
}
static uint32_t recv(uint32_t dsp, uint32_t command) {  // RecvDataIsReady / RecvData, register 0
  uint32_t* cmd = t_cmd();
  cmd[0] = command; cmd[1] = 0;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0);
  CHECK(cmd[0] == ((command & 0xFFFF0000u) | 0x80u));  // header: 2 normal words
  return cmd[2];
}
static uint32_t request0(uint32_t dsp, uint32_t header) {   // a request with no words
  uint32_t* cmd = t_cmd();
  cmd[0] = header;
  CHECK(dsp_send(dsp) == 0);
  return cmd[1];
}

void test_main(void) {
  uint32_t ev = 0;
  const uint32_t dsp = dsp_ready(&ev);
  snd_event = ev;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00160000u;                               // GetSemaphoreEventHandle
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0 && cmd[3] != 0);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP
  struct Regs t = {{0x18, (uint32_t)snd_thread, 0, (uint32_t)(snd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // runs at once and waits
  CHECK(t.r[0] == 0 && snd_wakes == 0);
  dsp_set_semaphore(dsp, 0x4000);                     // the start-up's signal, as the game
  CHECK(snd_wakes == 1);
  CHECK(tick() < 1250000u);
  sleep_ms(10);
  CHECK(snd_wakes == 3);                              // frames 1 and 2
  // The sleep request: one interrupt, at once (the sound thread outranks main).
  dsp_write_pipe(dsp, 2, 3);
  CHECK(snd_wakes == 4);
  CHECK(recv(dsp, 0x00020040u) == 1);                 // RecvDataIsReady: ready
  CHECK(recv(dsp, 0x00010040u) == 1);                 // RecvData: the sleep's answer
  sleep_ms(20);
  CHECK(snd_wakes == 4);                              // asleep: no audio frame in 20 ms
  // Unregister, unload, reload, register a new event (the old one is signalled by hand here so
  // that the sound thread moves over to the new one).
  cmd[0] = 0x00150082u; cmd[1] = 2; cmd[2] = 2; cmd[3] = 0; cmd[4] = 0;
  CHECK(dsp_send(dsp) == 0 && cmd[0] == 0x00150040u && cmd[1] == 0);
  CHECK(request0(dsp, 0x00120000u) == 0);             // UnloadComponent
  CHECK(cmd[0] == 0x00120040u);
  static uint8_t component[0x40] __attribute__((aligned(8)));
  cmd[0] = 0x001100C2u; cmd[1] = sizeof component; cmd[2] = 0xFF; cmd[3] = 0xFF;
  cmd[4] = (sizeof component << 4) | 0xA; cmd[5] = (uint32_t)component;
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0 && cmd[2] == 1);   // loaded again
  struct Regs e = {{0, 1, 0, 0, 0, 0}};               // CreateEvent, STICKY
  svc_call(0x17, &e);
  cmd[0] = 0x00150082u; cmd[1] = 2; cmd[2] = 2; cmd[3] = 0; cmd[4] = e.r[1];
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0);
  cmd[0] = 0x00160000u;                               // GetSemaphoreEventHandle again (the
  CHECK(dsp_send(dsp) == 0 && cmd[1] == 0 && cmd[2] == 0);   // game closed its handle)
  struct Regs g = {{cmd[3], 0, 0, 0, 0, 0}};
  svc_call(0x18, &g);                                 // a live event handle: SignalEvent works
  CHECK(g.r[0] == 0);
  snd_event = e.r[1];
  struct Regs s = {{ev, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent: the sound thread moves over
  CHECK(snd_wakes == 5);
  sleep_ms(20);
  CHECK(snd_wakes == 5);                              // reloaded, still asleep
  // The wake-up: nothing until SetSemaphore 0x4000, then the event once and the pipe answer.
  dsp_write_pipe(dsp, 2, 2);
  CHECK(snd_wakes == 5);
  dsp_set_semaphore(dsp, 0x4000);
  CHECK(snd_wakes == 6);
  static uint16_t pipe[2];
  cmd[0] = 0x001000C0u; cmd[1] = 2; cmd[2] = 0; cmd[3] = 2;
  cmd[0x40] = (2u << 14) | 2; cmd[0x41] = (uint32_t)pipe;
  CHECK(dsp_send(dsp) == 0 && cmd[2] == 2 && pipe[0] == 15);  // the count of structures
  sleep_ms(10);
  CHECK(snd_wakes == 8);                              // audio frames again: two in 10 ms
  PASS("dsp_sleep_wake");
}
