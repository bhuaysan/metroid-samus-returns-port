#include "vblank_test.h"

// An exited thread leaves the set of threads the last VBlank woke before its slot can be reused.
// A and C both wait on a STICKY relay event; one VBlank wakes both (A in slot 1, C in slot 2).
// A exits, C clears the relay event and creates B, which reuses A's slot 1 and outranks C, then B
// waits on the relay event. C exits. B must not be treated as one of the threads the earlier
// VBlank woke: the next VBlank wakes B, whose wait returns and ends the test.
static uint32_t relay;
static uint64_t stack_a[256], stack_c[256], stack_b[256];

static void a_thread(uint32_t arg) {
  (void)arg;
  vb_wait(relay);
  vb_exit_thread();
}
static void b_thread(uint32_t arg) {
  (void)arg;
  CHECK(vb_wait(relay) == 0);                         // VBlank pair 2 wakes B
  PASS("gsp_vblank_slot_reuse");
  t_exit();
}
static void c_thread(uint32_t arg) {
  (void)arg;
  vb_wait(relay);
  vb_clear(relay);                                    // STICKY: clear after the first pair
  struct Regs c = {{0x30, (uint32_t)b_thread, 0, (uint32_t)(stack_b + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // B runs at once (outranks C) and waits
  CHECK(c.r[0] == 0);
  vb_exit_thread();
}

void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  relay = vb_new_event(1);                            // STICKY: one VBlank wakes both waiters
  CHECK(gsp_map(gsp_register(gsp, 1, 0, relay)) == 0);
  struct Regs ca = {{0x31, (uint32_t)a_thread, 0, (uint32_t)(stack_a + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &ca);
  CHECK(ca.r[0] == 0);
  struct Regs cc = {{0x32, (uint32_t)c_thread, 0, (uint32_t)(stack_c + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cc);
  CHECK(cc.r[0] == 0);
  const uint32_t blocker = vb_new_event(0);           // nobody signals it: main stays blocked
  CHECK(vb_wait(blocker) == 0);
  PASS("gsp_vblank_slot_reuse");       // reaching this line is the failure
}
