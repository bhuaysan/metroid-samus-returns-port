// frames: 2
#include "vblank_test.h"

// The VBlank grid is fixed from tick 0: pair k at ceil(k * 268111856 / 60). Service calls while
// main runs move the clock past pair 1 without raising it; the next idle raises that overdue pair
// at the current clock instead of jumping to pair 2's boundary, and pair 2 then falls on its grid
// (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware, the tick rate).
static uint32_t relay, done;
static volatile uint32_t count;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    while (vb_int()[1] != 0) {
      const uint32_t i = vb_int()[0];
      count = count + 1;
      vb_int()[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
    }
    if (done != 0) {
      struct Regs s = {{done, 0, 0, 0, 0, 0}};
      svc_call(0x18, &s);                             // SignalEvent: wakes main
    }
  }
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  done = gsp_new_event();
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  uint64_t now = vb_tick();
  while (now <= VB_PAIR_1) now = vb_tick();           // about 16,700 calls of 268 ticks
  CHECK(vb_wait(done) == 0);                          // the first pair, overdue
  CHECK(count == 2);
  const uint64_t after = vb_tick();
  CHECK(after > now && after < now + 8ull * 268u);    // at once: not moved to pair 2
  CHECK(vb_wait(done) == 0);                          // the second pair, on its grid
  CHECK(vb_tick() == VB_PAIR_2 + 3ull * 268u);
  PASS("clock_vblank_overdue");
  for (;;) CHECK(vb_wait(done) == 0);                 // pair 3 ends the run
}
