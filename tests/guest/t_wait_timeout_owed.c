#include "vblank_test.h"

// A grid point the clock passed by service-call steps while a VBlank could be raised stays due,
// even when "skip PDC" is set before the next idle and cleared after it. Main steps the clock
// past pair 1, sets skip PDC, and a 1 ms timed wait ends without a VBlank (the jump passes no
// grid point: pair 2 is later). After skip PDC is cleared, the next idle raises the overdue
// pair 1 at once. Flags bit 0 and the PDC pair are 3dbrew "GSP Shared Memory"
// (https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue); the tick rate is 3dbrew
// "Hardware" (https://www.3dbrew.org/wiki/Hardware).
#define TIMEOUT 0x09401BFEu
#define WAIT_1MS 268112ull

static uint32_t relay;
static volatile uint32_t vb_count;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    while (vb_int()[1] != 0) {
      const uint32_t i = vb_int()[0];
      vb_count = vb_count + 1;
      vb_int()[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
    }
  }
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  const uint32_t e = vb_new_event(0);                 // never signalled
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread: the reader waits at once
  CHECK(c.r[0] == 0);
  uint64_t now = vb_tick();
  while (now <= VB_PAIR_1) now = vb_tick();           // steps pass pair 1 without an idle
  vb_int()[3] = 1;                                    // skip PDC: no VBlank can be raised
  CHECK(vb_wait_timeout(e, 1000000u, 0) == TIMEOUT);
  CHECK(vb_count == 0);
  const uint64_t a = vb_tick();
  CHECK(a + 268u + WAIT_1MS < VB_PAIR_2);
  vb_int()[3] = 0;
  CHECK(vb_wait_timeout(e, 1000000u, 0) == TIMEOUT);
  CHECK(vb_count == 2);                               // pair 1 was still owed, and came at once
  CHECK(vb_tick() == a + 268u + WAIT_1MS + 268u);     // the wait was not cut short
  PASS("wait_timeout_owed");
}
