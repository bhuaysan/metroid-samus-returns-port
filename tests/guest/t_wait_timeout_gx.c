#include "transfer_test.h"

// A timed wait does not hold back pending GX completions. With one DisplayTransfer finished and
// nobody ready, the completion is written and the relay event signalled at once (the reader,
// priority 0x2F, takes id 4), before the clock jumps to the wait's deadline: 1 ms (268112 ticks)
// ends long before grid point 1 (4468531, 3dbrew "Hardware",
// https://www.3dbrew.org/wiki/Hardware), so the completion must not wait for a VBlank or for the
// timeout. The timeout result is 0x09401BFE (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC).
#define TIMEOUT 0x09401BFEu

static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}

void test_main(void) {
  dt_setup(1);
  CHECK(vb_start_reader() == 0);
  const uint32_t e = gsp_new_event();                 // never signalled
  dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_count == 0);                               // nothing is written before the idle
  uint64_t a = tick();
  CHECK(a + 268u + 268112u < 4468531u);
  uint32_t h = e;
  struct Regs w = {{1000000u, (uint32_t)&h, 1, 0, 0, 0}};
  svc_call(0x25, &w);
  CHECK(w.r[0] == TIMEOUT);
  CHECK(vb_count == 1 && vb_seen[0] == 4);            // the completion, at once
  CHECK(tick() == a + 268u + 268112u + 268u);         // and the timeout at its deadline
  PASS("wait_timeout_gx");
}
