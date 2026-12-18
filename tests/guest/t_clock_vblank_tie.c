#include "vblank_test.h"

// A sleep that ends exactly on a VBlank grid point: the pair goes first, even when the sleeper
// has a higher priority than the relay waiter. Main (0x30) sleeps to pair 1 while a relay waiter
// (0x31) waits on the relay event. The waiter records its sequence after its wait, then signals
// done; main records its own sequence after SleepThread and waits for done. The relay waiter
// must run first, so its sequence is before main's. Pair 1 is at ceil(268111856 / 60) ticks
// (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware, the 268,111,856 Hz tick rate).
static uint32_t relay, done;
static volatile uint32_t seq, r_seq, m_seq;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  CHECK(vb_wait(relay) == 0);
  r_seq = ++seq;
  struct Regs s = {{done, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                               // SignalEvent: wakes main
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    vb_clear(relay);
  }
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  done = vb_new_event(0);
  struct Regs c = {{0x31, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  const uint64_t a = vb_tick();
  CHECK(a + 268u < VB_PAIR_1);
  vb_sleep(vb_ns_for_ticks(VB_PAIR_1 - (a + 268u)), 0);
  m_seq = ++seq;
  CHECK(vb_wait(done) == 0);
  CHECK(r_seq != 0 && r_seq < m_seq);
  PASS("clock_vblank_tie");
}
