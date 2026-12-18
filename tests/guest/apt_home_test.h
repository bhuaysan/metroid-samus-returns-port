// Shared setup for the programs about APT notifications, the shell and the Home Menu: the
// frames run (the GSP relay event and a reader that signals vb_done once per VBlank pair),
// HID's shared memory is mapped (the script's lines are held only then), and, if init, APT is
// initialized as the game does it: AppID 0x300, AppletAttr 0; its two events are kept. Header
// only.
#ifndef TESTS_GUEST_APT_HOME_TEST_H
#define TESTS_GUEST_APT_HOME_TEST_H
#include "apt_test.h"
#include "hid_test.h"
#include "transfer_test.h"

static uint32_t ah_apt, ah_notification, ah_resume;

static inline void ah_setup(int init) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  ah_apt = apt_session();
  if (!init) return;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  struct Regs q = {{ah_apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  CHECK(q.r[0] == 0 && cmd[1] == 0);
  ah_notification = cmd[3];
  ah_resume = cmd[4];
}
// WaitSynchronizationN for any of n handles, no timeout: the index of the one that woke it.
static inline uint32_t ah_wait(const uint32_t* handles, uint32_t n) {
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)handles, n, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  CHECK(w.r[0] == 0);
  return w.r[1];
}
static inline void ah_clear(uint32_t event) {          // ClearEvent
  struct Regs c = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);
  CHECK(c.r[0] == 0);
}
static inline uint32_t ah_send(void) {                 // SendSyncRequest on APT:A; the result
  struct Regs q = {{ah_apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
#endif  // TESTS_GUEST_APT_HOME_TEST_H
