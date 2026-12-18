#include "vblank_test.h"

// A VBlank pair queues PDC0 (2) then PDC1 (3) in client 0's interrupt queue, after the unread
// entries, and signals the relay event so a waiter returns with the queue already filled. The
// list wraps at 0x34 entries (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue).
static uint32_t relay, done;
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
    struct Regs s = {{done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: wakes main
  }
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  done = vb_new_event(0);
  struct Regs c = {{0x31, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  uint64_t now = vb_tick();
  while (now <= VB_PAIR_1) now = vb_tick();           // service calls pass pair 1 without a VBlank
  CHECK(vb_count == 0 && vb_int()[0] == 0 && vb_int()[1] == 0);   // no pair before the first idle
  for (uint32_t i = 4; i < 0xC; ++i) CHECK(vb_int()[i] == 0);     // missed PDC words zero
  CHECK(vb_wait(done) == 0);                          // pair 1, overdue at the first idle
  CHECK(vb_count == 2);                               // reader took both ids
  CHECK(vb_int()[0] == 2 && vb_int()[1] == 0);        // index 2, count 0
  CHECK(vb_list()[0] == 2 && vb_list()[1] == 3);      // PDC0 then PDC1
  CHECK(vb_int()[2] == 0 && vb_int()[3] == 0);        // missed others and flags untouched
  for (uint32_t i = 4; i < 0xC; ++i) CHECK(vb_int()[i] == 0);     // missed PDC0/PDC1 words zero

  vb_int()[0] = 0x33;                                 // the list wraps after 0x33
  vb_int()[1] = 0;
  CHECK(vb_wait(done) == 0);                          // VBlank pair 2
  CHECK(vb_count == 4);
  CHECK(vb_int()[0] == 1 && vb_int()[1] == 0);        // wrapped index 1, count 0
  CHECK(vb_list()[0x33] == 2 && vb_list()[0] == 3);   // PDC0 at the last slot, PDC1 at 0
  for (uint32_t i = 4; i < 0xC; ++i) CHECK(vb_int()[i] == 0);     // missed PDC0/PDC1 words zero
  PASS("gsp_vblank");
}
