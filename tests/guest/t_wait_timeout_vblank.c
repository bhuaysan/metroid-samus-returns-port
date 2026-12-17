#include "vblank_test.h"

// A timed wait and a sleeper run across VBlank grid points. The reader gets every pair at
// ceil(k * 268111856 / 60) ticks; each deadline wakes at its own time instead of on a pair's
// grid. 50 ms is ceil(50e6 * 268111856 / 1e9) = 13405593 ticks; the timeout result is
// 0x09401BFE (3dbrew "SVC", https://www.3dbrew.org/wiki/SVC, Kernel error-codes; the tick rate
// is 3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware).
#define TIMEOUT 0x09401BFEu
#define WAIT_50MS 13405593ull
static uint32_t relay;
static volatile uint32_t count, seen[8];
static uint64_t stack_reader[256], stack_sleeper[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    while (vb_int()[1] != 0) {
      const uint32_t i = vb_int()[0];
      if (count < 8) seen[count] = vb_list()[i];
      count = count + 1;
      vb_int()[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
    }
  }
}
static void sleeper(uint32_t arg) {                   // 1 s, far past main's deadline
  (void)arg;
  for (;;) vb_sleep(1000000000u, 0);
}
static uint32_t wait_50ms(uint32_t event) {
  return vb_wait_timeout(event, 50000000u, 0);
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  const uint32_t e = gsp_new_event();                 // never signalled
  uint64_t a = vb_tick();
  CHECK(a < VB_PAIR_1 - 268ull);
  CHECK(wait_50ms(e) == TIMEOUT);
  CHECK(count == 6);                                  // three pairs, ids 2 and 3 each
  CHECK(seen[0] == 2 && seen[1] == 3 && seen[4] == 2 && seen[5] == 3);
  CHECK(vb_tick() == a + 268u + WAIT_50MS + 268ull);  // woken at the deadline, by the clock
  // A sleeper does not hold the VBlanks back: the next 50 ms raise three pairs too.
  struct Regs cs = {{0x31, (uint32_t)sleeper, 0, (uint32_t)(stack_sleeper + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cs);
  CHECK(cs.r[0] == 0);
  a = vb_tick();
  CHECK(wait_50ms(e) == TIMEOUT);                      // the sleeper runs first, then sleeps
  CHECK(count == 12);
  CHECK(vb_tick() == a + 268u + WAIT_50MS + 268ull);
  PASS("wait_timeout_vblank");
}
