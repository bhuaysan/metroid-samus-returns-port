#include "vblank_test.h"
#include "dsp_test.h"

// With DSP audio frames and VBlank pairs active, a wake time on an audio frame's grid and a wake time on a
// VBlank pair's grid are ordered: VBlank is raised before a wake at the same tick, while the wake
// runs before an audio frame at the same tick. After the VBlank tie the next pair is still on its
// grid and the audio frames in between are all raised. Tick grids: audio frame a at
// ceil(a * 268111856 * 20 / 4091), VBlank pair k at ceil(k * 268111856 / 60) (3dbrew "Hardware",
// https://www.3dbrew.org/wiki/Hardware, the 268,111,856 Hz tick rate; "DSP Memory Region",
// https://www.3dbrew.org/wiki/DSP_Memory_Region, 160 samples a frame).
// 20 ms in ticks is ceil(20e6 * 268111856 / 1e9) = 5362238.
#define TIMEOUT 0x09401BFEu
#define SLEEP_20MS 5362238ull
static uint32_t relay, audio_event, quiet;
static volatile uint32_t log_n, log_type[16];
static volatile uint64_t log_tick[16];
static uint64_t stack_vb[256], stack_audio[256];

static void record(uint32_t type, uint64_t tick) {
  const uint32_t at = log_n;
  if (at < 16) {
    log_type[at] = type;
    log_tick[at] = tick;
  }
  log_n = at + 1;
}
static void vb_reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    record(1, vb_tick() - 268ull);
    vb_clear(relay);
  }
}
static void audio_reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    uint32_t event = audio_event;
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&event, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0);
    record(2, vb_tick() - 268ull);
    vb_clear(audio_event);
  }
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  const uint32_t dsp = dsp_ready(&audio_event);
  quiet = vb_new_event(0);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP

  // A wake at audio frame 1's grid (1310740): the wake runs first, so the frame is not raised
  // yet when the sleeper returns.
  const uint64_t n1 = vb_tick();
  const uint64_t d1 = 1310740ull - n1 - 268ull;
  CHECK(d1 > 0);
  vb_sleep(vb_ns_for_ticks(d1), 0);
  CHECK(vb_int()[1] == 0);                            // no VBlank pair yet
  CHECK(vb_wait_timeout(audio_event, 0, 0) == TIMEOUT);   // audio frame 1 not raised yet
  CHECK(vb_wait(audio_event) == 0);                   // next idle raises it
  CHECK(vb_tick() == 1311544ull);                     // 1310740 + 3 * 268
  vb_clear(audio_event);
  CHECK(vb_int()[1] == 0);

  // A timeout at VBlank pair 1's grid (4468531): the pair is queued before the timeout wakes.
  const uint64_t n2 = vb_tick();
  const uint64_t d2 = VB_PAIR_1 - n2 - 268ull;
  CHECK(d2 > 0);
  CHECK(vb_wait_timeout(quiet, vb_ns_for_ticks(d2), 0) == TIMEOUT);
  CHECK(vb_int()[0] == 0 && vb_int()[1] == 2);        // pair 1 already queued
  CHECK(vb_list()[0] == 2 && vb_list()[1] == 3);
  CHECK(vb_tick() == VB_PAIR_1 + 268ull);
  vb_clear(audio_event);                              // frames 2 and 3 were raised on their grids
  vb_clear(relay);
  vb_int()[0] = 0;
  vb_int()[1] = 0;

  // After the tie, pair 2 is still on its grid (8937062) and audio frames 4-7 are raised on
  // theirs around it while main sleeps 20 ms: 5242960, 6553700, 7864440, pair 2, 9175180.
  struct Regs cv = {{0x20, (uint32_t)vb_reader, 0, (uint32_t)(stack_vb + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cv);
  CHECK(cv.r[0] == 0);
  struct Regs ca = {{0x21, (uint32_t)audio_reader, 0, (uint32_t)(stack_audio + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &ca);
  CHECK(ca.r[0] == 0);
  const uint64_t a = vb_tick();
  vb_sleep(20000000u, 0);
  const uint64_t b = vb_tick();
  CHECK(b == a + 268ull + SLEEP_20MS + 268ull);
  CHECK(log_n == 5);
  static const uint32_t types[5] = {2, 2, 2, 1, 2};
  static const uint64_t ticks[5] = {5242960ull, 6553700ull, 7864440ull, VB_PAIR_2, 9175180ull};
  for (uint32_t i = 0; i < 5; ++i) {
    CHECK(log_type[i] == types[i]);
    CHECK(log_tick[i] == ticks[i]);
  }
  CHECK(vb_int()[0] == 0 && vb_int()[1] == 2);
  PASS("clock_wake_order");
}
