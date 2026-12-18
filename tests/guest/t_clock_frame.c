#include "vblank_test.h"

// The pair clock is ceil(k * 268111856 / 60), a fixed grid: service calls inside a frame move
// the virtual clock, but the next pair is still raised on its own grid point, not shifted by
// them. A sleep that passes a boundary raises that boundary's pair while main sleeps; the next
// pair goes to the boundary after it (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware,
// the tick rate).
static uint32_t relay, done;
static volatile uint32_t count, seen[8];
static uint64_t stack_reader[256];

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
    struct Regs s = {{done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: wakes main
  }
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  done = gsp_new_event();
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  CHECK(vb_tick() == 9ull * 268u);                    // setup calls, reader's first wait, this one
  CHECK(vb_wait(done) == 0);                          // every thread waits: the first pair
  CHECK(count == 2 && seen[0] == 2 && seen[1] == 3);
  CHECK(vb_tick() == VB_PAIR_1 + 3ull * 268u);        // pair 1, the reader's 2 calls, this one
  CHECK(vb_tick() == VB_PAIR_1 + 4ull * 268u);
  CHECK(vb_wait(done) == 0);                          // the second pair
  CHECK(vb_tick() == VB_PAIR_2 + 3ull * 268u);        // pair 2: the calls did not add
  struct Regs s = {{20000000, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);                                 // its step, 20 ms = 5362238: past pair 3
  CHECK(vb_tick() == VB_PAIR_2 + 5ull * 268u + 5362238ull);   // woken at its own time
  CHECK(count == 6);                                  // pair 3 came in the sleep
  CHECK(vb_wait(done) == 0);                          // its signal, at once (ONESHOT, unread)
  CHECK(vb_wait(done) == 0);                          // the fourth pair
  CHECK(count == 8);
  CHECK(vb_tick() == VB_PAIR_4 + 3ull * 268u);        // pair 4
  PASS("clock_frame");
}
