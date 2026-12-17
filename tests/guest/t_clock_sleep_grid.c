#include "dsp_test.h"
#include "vblank_test.h"

// With DSP audio frames and VBlank pairs active, the virtual clock never passes a VBlank grid
// point without raising its pair. When no thread can run, the clock moves to the earliest of the
// next grid point, the next audio frame and the earliest wake time; a sleep or a timed wait
// across k grid points raises k pairs, each on its own grid point, and the sleeper still wakes at
// its own time. Grid point k is at ceil(k * 268111856 / 60): 4468531, 8937062, 13405593,
// 17874124, 22342655, 26811186, 31279717, 35748248; audio frame k is at
// ceil(k * 268111856 * 20 / 4091) (1310740, 2621480, ...; none falls within 60,000 ticks before
// one of those grid points). Every service call adds 268 ticks. 20 ms is 5362238 ticks, 50 ms
// 13405593, 2 ms 536224, 1 ms 268112 (rounded up). The reader (0x2F) reads the clock first thing
// after each wake-up: grid point + 268. At 20 s (5362237120 ticks) VBlank pair 1200 and audio
// frame 4091 fall due at the same tick, the first meeting of the two grids: 1200 : 4091 =
// 60 : 204.55. The timeout result is 0x09401BFE (3dbrew "SVC", https://www.3dbrew.org/wiki/SVC,
// Kernel error-codes; the tick rate is 3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware;
// the 160 samples a frame are 3dbrew "DSP Memory Region",
// https://www.3dbrew.org/wiki/DSP_Memory_Region).
#define TIMEOUT 0x09401BFEu
#define T20 5362237120ull
static const uint32_t kGrid[7] = {4468531u,  8937062u,  13405593u, 17874124u,
                                  22342655u, 26811186u, 31279717u};
static uint32_t relay, snd_event;
static volatile uint32_t pairs, wakes, snd_frames;
static volatile uint64_t at[8];
static uint64_t rd_stack[256], snd_stack[256];

static void rd(uint32_t arg) {                         // takes the queue's ids, counts the pairs
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    const uint64_t now = vb_tick();
    if (wakes < 8) at[wakes] = now;
    wakes = wakes + 1;
    while (vb_int()[1] != 0) {
      if (vb_list()[vb_int()[0]] == 3) pairs = pairs + 1;   // PDC1 ends a pair
      vb_int()[0] = (uint8_t)(vb_int()[0] + 1 == 0x34 ? 0 : vb_int()[0] + 1);
      vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
    }
  }
}
static void snd(uint32_t arg) {                        // the game's sound thread, in small
  (void)arg;
  for (;;) {
    CHECK(vb_wait(snd_event) == 0);
    vb_clear(snd_event);                              // STICKY
    snd_frames = snd_frames + 1;
  }
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  struct Regs c1 = {{0x2F, (uint32_t)rd, 0, (uint32_t)(rd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c1);
  CHECK(c1.r[0] == 0);
  const uint32_t dsp = dsp_ready(&snd_event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_set_semaphore(dsp, 0x4000);                     // the start-up's signal
  vb_clear(snd_event);                                // cleared: snd waits for frame 1
  struct Regs c2 = {{0x18, (uint32_t)snd, 0, (uint32_t)(snd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c2);
  CHECK(c2.r[0] == 0 && snd_frames == 0);
  // k = 1: 20 ms from below grid point 1 wakes between grid points 1 and 2.
  uint64_t a = vb_tick();
  CHECK(a + 268u < kGrid[0]);
  vb_sleep(20000000u, 0);
  CHECK(vb_tick() == a + 268u + 5362238u + 268u);     // at its own time
  CHECK(pairs == 1 && wakes == 1 && at[0] == kGrid[0] + 268u);
  // k = 3: 50 ms from there wakes between grid points 4 and 5.
  a = vb_tick();
  CHECK(a + 268u + 13405593u > kGrid[3] && a + 268u + 13405593u < kGrid[4]);
  vb_sleep(50000000u, 0);
  CHECK(vb_tick() == a + 268u + 13405593u + 268u);
  CHECK(pairs == 4 && wakes == 4);
  for (uint32_t k = 1; k < 4; ++k) CHECK(at[k] == kGrid[k] + 268u);
  // A timed wait across grid points 5, 6 and 7: the same.
  const uint32_t e = vb_new_event(0);
  a = vb_tick();
  CHECK(a + 268u + 13405593u > kGrid[6] && a + 268u + 13405593u < 35748248u);
  CHECK(vb_wait_timeout(e, 50000000u, 0) == TIMEOUT);
  CHECK(vb_tick() == a + 268u + 13405593u + 268u);
  CHECK(pairs == 7 && wakes == 7);
  for (uint32_t k = 4; k < 7; ++k) CHECK(at[k] == kGrid[k] + 268u);
  // 20 s of sleeps, 2 ms each, then 1 ms: the clock ends past 20 s and before audio frame 4092
  // (T20 + 1310740) and VBlank pair 1201. Every pair and every audio frame up to 20 s came.
  while (vb_tick() <= T20) vb_sleep(2000000u, 0);
  vb_sleep(1000000u, 0);
  const uint64_t end = vb_tick();
  CHECK(end > T20 && end < T20 + 1310740u);
  CHECK(pairs == 1200);
  CHECK(snd_frames == 4091);
  PASS("clock_sleep_grid");
}
