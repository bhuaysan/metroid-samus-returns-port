#include "vblank_test.h"
#include "dsp_test.h"

// With DSP audio frames and the VBlank pair of both screens active, main sleeps 50 ms
// and then does a 25 ms timed wait. Audio frames (160 samples at 32728 Hz: frame k at
// ceil(k * 268111856 * 20 / 4091) ticks) and VBlank pairs (pair k at ceil(k * 268111856 / 60))
// are raised in clock order on their grids, every pair and frame is seen, and main wakes at its
// own deadlines. 50 ms in ticks is ceil(50e6 * 268111856 / 1e9) = 13405593; 25 ms is 6702797.
// 3dbrew "Hardware" (https://www.3dbrew.org/wiki/Hardware) gives the 268,111,856 Hz tick rate,
// "DSP Memory Region" (https://www.3dbrew.org/wiki/DSP_Memory_Region) the 160 samples a frame.
#define SLEEP_50MS 13405593ull
#define WAIT_25MS 6702797ull
static uint32_t relay, audio_event, quiet;
static volatile uint32_t log_n, log_type[32];
static volatile uint64_t log_tick[32];
static uint64_t stack_vb[256], stack_audio[256];

static void record(uint32_t type, uint64_t tick) {
  const uint32_t at = log_n;
  if (at < 32) {
    log_type[at] = type;
    log_tick[at] = tick;
  }
  log_n = at + 1;
}
static void vb_reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    record(1, vb_tick() - 268ull);                    // the pair's grid tick
    vb_clear(relay);
  }
}
static void audio_reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    uint32_t event = audio_event;
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&event, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);                               // WaitSynchronizationN, no timeout
    CHECK(w.r[0] == 0);
    record(2, vb_tick() - 268ull);                    // the frame's grid tick
    vb_clear(audio_event);                            // STICKY
  }
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  const uint32_t dsp = dsp_ready(&audio_event);
  quiet = vb_new_event(0);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP
  struct Regs cv = {{0x20, (uint32_t)vb_reader, 0, (uint32_t)(stack_vb + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cv);
  CHECK(cv.r[0] == 0);
  struct Regs ca = {{0x21, (uint32_t)audio_reader, 0, (uint32_t)(stack_audio + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &ca);
  CHECK(ca.r[0] == 0);

  const uint64_t a = vb_tick();
  vb_sleep(50000000u, 0);                             // 50 ms
  const uint64_t b = vb_tick();
  CHECK(b == a + 268ull + SLEEP_50MS + 268ull);
  CHECK(log_n == 13);
  static const uint32_t types[19] = {2, 2, 2, 1, 2, 2, 2, 1, 2, 2, 2, 2, 1,
                                     2, 2, 2, 1, 2, 2};
  static const uint64_t ticks[19] = {
      1310740ull, 2621480ull, 3932220ull, VB_PAIR_1, 5242960ull,
      6553700ull, 7864440ull, VB_PAIR_2, 9175180ull, 10485920ull,
      11796660ull, 13107400ull, VB_PAIR_3,
      14418140ull, 15728880ull, 17039620ull, VB_PAIR_4, 18350360ull, 19661100ull};
  for (uint32_t i = 0; i < 13; ++i) {
    CHECK(log_type[i] == types[i]);
    CHECK(log_tick[i] == ticks[i]);
  }

  CHECK(vb_wait_timeout(quiet, 25000000u, 0) == 0x09401BFEu);   // 25 ms timeout
  const uint64_t c = vb_tick();
  CHECK(c == b + 268ull + WAIT_25MS + 268ull);
  CHECK(log_n == 19);
  for (uint32_t i = 13; i < 19; ++i) {
    CHECK(log_type[i] == types[i]);
    CHECK(log_tick[i] == ticks[i]);
  }
  PASS("clock_sleep_grid");
}
