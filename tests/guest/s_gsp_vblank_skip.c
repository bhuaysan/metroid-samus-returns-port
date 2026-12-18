// expect-stop: no guest thread can run: every one is waiting or has ended
#include "vblank_test.h"

// Flags bit 0 skips PDC (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): no VBlank pair is queued, so
// its grid points are skipped and neither the relay reader nor main waiting for an event nobody
// signals is woken. If a VBlank pair were queued, the reader would wake on the first pair and
// the next idle would stop with the last-VBlank text instead.
static uint32_t relay;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    while (vb_int()[1] != 0) {
      const uint32_t i = vb_int()[0];
      vb_int()[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
    }
  }
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  vb_int()[3] = 1;                                    // skip PDC
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  const uint32_t quiet = vb_new_event(0);
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_skip");       // reaching this line is the failure
}
