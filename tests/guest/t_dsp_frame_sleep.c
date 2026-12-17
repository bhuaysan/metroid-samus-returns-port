#include "dsp_test.h"
// Audio frames are raised in clock order with a sleeper's wake time, each on its grid point:
// frame k is at ceil(k * 268111856 * 20 / 4091) ticks. The DSP starts before frame 1 is due
// (1310740 ticks); main then sleeps 20 ms = 5362238 ticks. Frames 1-4 (1310740, 2621480,
// 3932220, 5242960) are due before it wakes, frame 5 (6553700) after: the sound thread (priority
// 0x18) sees exactly four, each at its own time (its ClearEvent and GetSystemTick add 536
// ticks), and main wakes at its own wake time.
static uint32_t snd_event;
static volatile uint32_t snd_frames, snd_tick[8];
static uint64_t snd_stack[256];
static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static void snd_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    uint32_t h = snd_event;
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);                               // WaitSynchronizationN, no timeout
    struct Regs c = {{snd_event, 0, 0, 0, 0, 0}};
    svc_call(0x19, &c);                               // ClearEvent: STICKY
    const uint64_t now = tick();
    if (snd_frames < 8) snd_tick[snd_frames] = (uint32_t)now;
    snd_frames = snd_frames + 1;
  }
}
void test_main(void) {
  const uint32_t dsp = dsp_ready(&snd_event);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP
  struct Regs t = {{0x18, (uint32_t)snd_thread, 0, (uint32_t)(snd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // runs at once and waits
  CHECK(t.r[0] == 0 && snd_frames == 0);
  const uint64_t a = tick();
  CHECK(a < 1310740u - 268u);
  struct Regs s = {{20000000, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);                                 // SleepThread 20 ms
  CHECK(snd_frames == 4);
  CHECK(snd_tick[0] == 1310740u + 536u && snd_tick[1] == 2621480u + 536u);
  CHECK(snd_tick[2] == 3932220u + 536u && snd_tick[3] == 5242960u + 536u);
  CHECK(tick() == a + 268u + 5362238u + 268u);        // the sleep's step, 20 ms, this call
  PASS("dsp_frame_sleep");
}
