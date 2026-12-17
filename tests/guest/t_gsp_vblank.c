#include "vblank_test.h"

// A VBlank pair queues PDC0 (2) then PDC1 (3) in client 0's interrupt queue, after the unread
// entries, and signals the relay event so a waiter returns with the queue already filled. The
// list wraps at 0x34 entries (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue).
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);

  CHECK(vb_wait(relay) == 0);                         // VBlank pair 1, at 4468531
  CHECK(vb_int()[0] == 0 && vb_int()[1] == 2);        // index 0, count 2
  CHECK(vb_list()[0] == 2 && vb_list()[1] == 3);      // PDC0 then PDC1
  CHECK(vb_int()[2] == 0 && vb_int()[3] == 0);        // missed and flags untouched

  vb_int()[0] = 0x33;                                 // the list wraps after 0x33
  vb_int()[1] = 0;
  CHECK(vb_wait_timeout(relay, 100000000u, 0) == 0);  // VBlank pair 2 (timeout stays pending)
  CHECK(vb_int()[0] == 0x33 && vb_int()[1] == 2);
  CHECK(vb_list()[0x33] == 2 && vb_list()[0] == 3);   // PDC0 at the last slot, PDC1 at 0
  PASS("gsp_vblank");
}
