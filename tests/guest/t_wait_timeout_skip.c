#include "vblank_test.h"

// When no VBlank can be raised (flags bit 0 "skip PDC"), the clock jumps to a timed wait's
// deadline and the grid points it passes go without a VBlank; they are not owed later. 50 ms
// (13405593 ticks) passes grid points 1-3; after "skip PDC" is cleared, a 1 ms wait ends before
// grid point 4 (17874124), so the reader sees no VBlank at all. Flags bit 0 and the PDC pair are
// 3dbrew "GSP Shared Memory" (https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue);
// the tick rate is 3dbrew "Hardware" (https://www.3dbrew.org/wiki/Hardware).
#define TIMEOUT 0x09401BFEu
#define WAIT_50MS 13405593ull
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
static uint32_t start_reader(void) {                 // CreateThread at priority 0x2F
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  return c.r[0];
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  const uint32_t e = vb_new_event(0);                 // never signalled
  vb_int()[3] = 1;                                    // skip PDC: no VBlank can be raised
  uint64_t a = vb_tick();
  CHECK(a < VB_PAIR_1 - 268u);
  CHECK(vb_wait_timeout(e, 50000000u, 0) == TIMEOUT);
  CHECK(vb_tick() == a + 268u + WAIT_50MS + 268u);
  CHECK(vb_int()[1] == 0);
  vb_int()[3] = 0;
  CHECK(start_reader() == 0);
  a = vb_tick();
  CHECK(a + 268u + WAIT_1MS < VB_PAIR_4);
  CHECK(vb_wait_timeout(e, 1000000u, 0) == TIMEOUT);
  CHECK(vb_count == 0);                               // the passed grid points are not owed
  CHECK(vb_tick() == a + 268u + WAIT_1MS + 268u);
  PASS("wait_timeout_skip");
}
