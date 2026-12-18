// frames: 6
#include "apt_home_test.h"

// APT keeps its own reference to the two events of Initialize, so a HOME after the game has
// closed both handles still signals the notification event, which nobody else holds, and
// nothing else. The script (f_apt_notify_closed.input) has "3 HOME". Without APT's reference the
// close deletes both events and the next two CreateEvent of the same size get their memory back
// (the allocator's per-thread cache, last freed first: x the resume event's, y the notification
// event's); the HOME would then signal y. z is signalled, so the wait below returns at once,
// with the index of the first signalled handle.
static uint32_t new_event(void) {                     // CreateEvent, STICKY like APT's
  struct Regs e = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  return e.r[1];
}
void test_main(void) {
  ah_setup(1);
  struct Regs c = {{ah_notification, 0, 0, 0, 0, 0}};
  svc_call(0x23, &c);                                 // CloseHandle, notification first
  CHECK(c.r[0] == 0);
  struct Regs d = {{ah_resume, 0, 0, 0, 0, 0}};
  svc_call(0x23, &d);
  CHECK(d.r[0] == 0);
  const uint32_t x = new_event(), y = new_event(), z = new_event();
  struct Regs s = {{z, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent z
  for (uint32_t frame = 0; frame < 4; ++frame) vb_wait(vb_done);   // past pair 3
  const uint32_t h[3] = {y, x, z};
  CHECK(ah_wait(h, 3) == 2);                          // neither y nor x was signalled
  PASS("apt_notify_closed");
  for (;;) vb_wait(vb_done);
}
