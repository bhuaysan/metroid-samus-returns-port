#include "vblank_test.h"

// 0x20 is the maximum PDC count (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): 0x1E unread entries plus a
// VBlank pair fill the count to exactly 0x20 without stopping; a reader then consumes all 0x20
// entries and leaves the index at 0x20.
static uint32_t relay, done;
static volatile uint32_t vb_count;
static uint64_t stack_reader[256];

static void reader(uint32_t arg) {
  (void)arg;
  CHECK(vb_wait(relay) == 0);
  CHECK(vb_int()[1] == 0x20);                         // filled to the maximum
  while (vb_int()[1] != 0) {
    const uint32_t i = vb_int()[0];
    vb_count = vb_count + 1;
    vb_int()[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
    vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
  }
  struct Regs s = {{done, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent: wakes main
  for (;;) CHECK(vb_wait(relay) == 0);
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  done = vb_new_event(0);
  vb_int()[0] = 0;
  vb_int()[1] = 0x1E;                                 // unread entries
  struct Regs c = {{0x31, (uint32_t)reader, 0, (uint32_t)(stack_reader + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  CHECK(vb_wait(done) == 0);
  CHECK(vb_count == 0x20);                            // reader took every entry
  CHECK(vb_int()[0] == 0x20 && vb_int()[1] == 0);     // final index 0x20, count 0
  CHECK(vb_list()[0x1E] == 2 && vb_list()[0x1F] == 3);
  PASS("gsp_vblank_edge");
}
