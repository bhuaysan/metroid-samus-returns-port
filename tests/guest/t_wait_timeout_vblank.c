#include "vblank_test.h"

// A timed wait and a sleeper run across three 60 Hz VBlank grid points. A reader thread gets
// every pair at ceil(k * 268111856 / 60) ticks; each deadline wakes at its own time instead of
// on a pair's grid. 55 ms and 52 ms in ticks: ceil(55e6 * 268111856 / 1e9) = 14746153 and
// ceil(52e6 * 268111856 / 1e9) = 13941817. The timeout result is 0x09401BFE (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC, Kernel error-codes).
#define TIMEOUT 0x09401BFEu
#define WAIT_55MS 14746153ull
#define SLEEP_52MS 13941817ull
static uint32_t relay, wait_event;
static volatile uint32_t frames;
static volatile uint64_t frame_tick[4], sleeper_ok, sleeper_done;
static uint64_t stack_reader[256], stack_sleeper[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    const uint64_t t = vb_tick();                     // pair at its grid, plus this call's step
    if (frames < 4) frame_tick[frames] = t;
    frames = frames + 1;
    vb_clear(relay);
  }
}
static void sleeper(uint32_t arg) {
  (void)arg;
  const uint64_t before = vb_tick();
  vb_sleep(52000000u, 0);                             // 52 ms
  const uint64_t after = vb_tick();
  sleeper_ok = after == before + 268ull + SLEEP_52MS + 268ull;
  sleeper_done = 1;
  vb_exit_thread();
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  wait_event = vb_new_event(0);
  struct Regs cr = {{0x20, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cr);
  CHECK(cr.r[0] == 0);
  struct Regs cs = {{0x31, (uint32_t)sleeper, 0, (uint32_t)(stack_sleeper + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cs);
  CHECK(cs.r[0] == 0);
  const uint64_t a = vb_tick();
  CHECK(vb_wait_timeout(wait_event, 55000000u, 0) == TIMEOUT);
  CHECK(vb_tick() == a + 268ull + WAIT_55MS + 268ull);
  CHECK(sleeper_done == 1 && sleeper_ok == 1);
  CHECK(frames == 3);
  CHECK(frame_tick[0] == VB_PAIR_1 + 268ull);
  CHECK(frame_tick[1] == VB_PAIR_2 + 268ull);
  CHECK(frame_tick[2] == VB_PAIR_3 + 268ull);
  CHECK(vb_list()[0] == 2 && vb_list()[1] == 3 && vb_list()[4] == 2 && vb_list()[5] == 3);
  PASS("wait_timeout_vblank");
}
