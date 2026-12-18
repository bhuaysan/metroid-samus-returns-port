// frames: 1
#include "vblank_test.h"

// The first idle after the counted pair ends the run, also when no VBlank can be raised any
// more. The thread pair 1 wakes sets "skip PDC" (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue, flags bit 0) and wakes main;
// then every thread waits, and no event is left. With --frames 1 that idle ends the run.
static uint32_t relay, done, never;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  CHECK(vb_wait(relay) == 0);
  vb_int()[3] = 1;                                    // skip PDC
  struct Regs s = {{done, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent: wakes main
  vb_wait(never);
  CHECK(0);
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  done = vb_new_event(0);
  never = vb_new_event(0);
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  CHECK(vb_wait(done) == 0);                          // after pair 1
  CHECK(vb_int()[3] == 1);
  PASS("vblank_gone");
  vb_wait(never);                                     // the idle after pair 1 ends the run
  CHECK(0);
}
