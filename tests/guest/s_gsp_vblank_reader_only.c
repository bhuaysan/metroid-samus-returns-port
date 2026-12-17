// expect-stop: no guest thread can run: every one is waiting, and the last VBlank ran only the threads it woke
#include "vblank_test.h"

// Only a thread that waits for the relay event runs again on each VBlank, while main waits for
// something nobody signals: the next VBlank stops by name instead of running forever.
static uint32_t relay;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    vb_clear(relay);
  }
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  const uint32_t quiet = vb_new_event(0);
  struct Regs c = {{0x31, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_reader_only");   // reaching this line is the failure
}
