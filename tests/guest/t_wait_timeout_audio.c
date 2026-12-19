#include "dsp_test.h"
// A timed wait in clock order with a running DSP's audio frames. Audio frame k is at
// ceil(k * 268111856 * 20 / 4091) ticks: 1310740, 2621480, 3932220 (t_dsp_frame_sleep). 1 ms is
// 268112 ticks, 10 ms 2681119. The sound thread (priority 0x18) outranks main (priority 0x30); its
// ClearEvent and GetSystemTick add 536 ticks before it reads the clock.
// (1) A deadline before the first frame: the clock jumps to it, no frame is raised.
// (2) A deadline after frames 1 and 2: each is raised at its own time, then the timeout.
// (3) With a sleeper (1 s) as well: a deadline before frame 3 still comes first; frame 3, which
//     comes before the sleeper's wake time, must not be raised before it.
#define TIMEOUT 0x09401BFEu
static uint32_t snd_event;
static volatile uint32_t snd_frames, snd_tick[8];
static uint64_t snd_stack[256], sleeper_stack[256];
static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static uint32_t wait_ns(uint32_t h, uint32_t ns) {    // one handle, any, with a timeout
  static uint32_t list[1];
  list[0] = h;
  struct Regs w = {{ns, (uint32_t)list, 1, 0, 0, 0}};
  svc_call(0x25, &w);
  return w.r[0];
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
static void sleeper(uint32_t arg) {                    // 1 s, far past every deadline here
  (void)arg;
  for (;;) {
    struct Regs s = {{1000000000u, 0, 0, 0, 0, 0}};
    svc_call(0x0A, &s);
  }
}
void test_main(void) {
  const uint32_t dsp = dsp_ready(&snd_event);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP
  struct Regs t = {{0x18, (uint32_t)snd_thread, 0, (uint32_t)(snd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // runs at once and waits
  CHECK(t.r[0] == 0 && snd_frames == 0);
  struct Regs ce = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &ce);                                // CreateEvent, ONESHOT: never signalled
  const uint32_t e = ce.r[1];
  // (1)
  uint64_t a = tick();
  CHECK(a + 268u + 268112u < 1310740u);
  CHECK(wait_ns(e, 1000000) == TIMEOUT);
  CHECK(snd_frames == 0);
  CHECK(tick() == a + 268u + 268112u + 268u);
  // (2)
  a = tick();
  CHECK(a + 268u + 2681119u > 2621480u + 1072u && a + 268u + 2681119u < 3932220u);
  CHECK(wait_ns(e, 10000000) == TIMEOUT);
  CHECK(snd_frames == 2);
  CHECK(snd_tick[0] == 1310740u + 536u && snd_tick[1] == 2621480u + 536u);
  CHECK(tick() == a + 268u + 2681119u + 268u);
  // (3) the sleeper is lower than main: it runs, and sleeps, once main waits.
  struct Regs c = {{0x31, (uint32_t)sleeper, 0, (uint32_t)(sleeper_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  a = tick();
  CHECK(a + 268u + 268u + 268112u < 3932220u);
  CHECK(wait_ns(e, 1000000) == TIMEOUT);
  CHECK(snd_frames == 2);                             // frame 3 not yet
  CHECK(tick() == a + 268u + 268112u + 268u);
  PASS("wait_timeout_audio");
}
