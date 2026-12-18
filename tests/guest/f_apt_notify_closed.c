// frames: 6
#include "apt_home_test.h"

// APT keeps its own reference to the two events of Initialize (ASSUMPTION in ipc_apt.cpp), so
// after the game has closed both handles the HOME of f_apt_notify_closed.input ("3 HOME") still
// signals the notification event and a valid SendParameter still signals the resume event, and
// neither signal reaches an event allocated afterwards. Without APT's references the close
// deletes both events and the next two CreateEvent of the same size get their memory back (the
// allocator's per-thread cache, last freed first: x the resume event's, y the notification
// event's); the HOME would then signal y and SendParameter would signal x. z is signalled, so
// the first wait below returns at once, with the index of the first signalled handle.
static uint32_t new_event(void) {                     // CreateEvent, STICKY like APT's
  struct Regs e = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  return e.r[1];
}
void test_main(void) {
  ah_setup(1);
  uint32_t* cmd = t_cmd();
  static uint8_t param[0x10], request[0x20];
  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 0x10; // ReceiveParameter: the start parameter
  cmd[0x40] = (0x10u << 14) | 2; cmd[0x41] = (uint32_t)param;
  CHECK(ah_send() == 0 && cmd[1] == 0 && cmd[3] == 1);
  ah_clear(ah_resume);                                // signalled since Initialize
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
  CHECK(ah_wait(h, 3) == 2);                          // neither y nor x was signalled by HOME
  ah_clear(z);
  cmd = t_cmd();
  cmd[0] = 0x000C0104u; cmd[1] = 0x300; cmd[2] = 0x101; cmd[3] = 0x10; cmd[4] = 0x20;
  cmd[5] = 0; cmd[6] = 0; cmd[7] = (0x20u << 14) | 2; cmd[8] = (uint32_t)request;
  CHECK(ah_send() == 0 && cmd[0] == 0x000C0040u && cmd[1] == 0);   // SendParameter
  struct Regs w = {{0, (uint32_t)h, 3, 0, 0, 0}};     // WaitSynchronizationN, timeout 0
  svc_call(0x25, &w);
  CHECK(w.r[0] == 0x09401BFEu);                       // neither x, y nor z was signalled
  PASS("apt_notify_closed");
  for (;;) vb_wait(vb_done);
}
