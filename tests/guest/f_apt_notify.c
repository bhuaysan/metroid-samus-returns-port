// frames: 7
#include "apt_home_test.h"

// The script's "3 HOME" and "5 SLEEP" (f_apt_notify.input) signal the notification event of
// APT Initialize at the idle of VBlank pairs 3 and 5, with HID's events, after GSP's relay event
// (threads.cpp idle_vblank). Main counts the pairs by the reader's vb_done; a thread at priority
// 0x2F waits for the notification event, clears it and asks InquireNotification, notes the value
// and main's count (woken in the idle of pair k, before main has counted that pair, it notes
// k - 1), and sends the replies this sequence needs: after HOME_BUTTON_1 (1) ReplySleepQuery
// REPLY_REJECT with no query outstanding, after SLEEP_QUERY (3) REPLY_ACCEPT, which APT answers
// with SLEEP_ACCEPTED (5) at once; after that ReplySleepNotificationComplete, which the shell
// opening at once answers with SLEEP_AWAKE (6), at once (ASSUMPTION in ipc_apt.cpp).
static volatile uint32_t frame, n, value[4], at[4];
static uint64_t stack[256];

static void reply_sleep_query(uint32_t reply) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x003E0080u; cmd[1] = 0x300; cmd[2] = reply;
  CHECK(ah_send() == 0);
  CHECK(cmd[0] == 0x003E0040u && cmd[1] == 0);
}

static void notified(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(ah_notification);
    ah_clear(ah_notification);                        // STICKY: cleared by the game
    uint32_t* cmd = t_cmd();
    cmd[0] = 0x000B0040u; cmd[1] = 0x300;             // InquireNotification
    CHECK(ah_send() == 0);
    CHECK(cmd[0] == 0x000B0080u && cmd[1] == 0);
    const uint32_t v = cmd[2];
    if (n < 4) {
      value[n] = v;
      at[n] = frame;
    }
    n = n + 1;
    if (v == 1) reply_sleep_query(0);
    if (v == 3) reply_sleep_query(1);
    if (v == 5) {
      cmd[0] = 0x003F0040u; cmd[1] = 0x300;           // ReplySleepNotificationComplete
      CHECK(ah_send() == 0);
      CHECK(cmd[0] == 0x003F0040u && cmd[1] == 0);
    }
  }
}

void test_main(void) {
  ah_setup(1);
  struct Regs t = {{0x2F, (uint32_t)notified, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread
  CHECK(t.r[0] == 0);
  while (frame < 6) {
    vb_wait(vb_done);
    frame = frame + 1;
  }
  CHECK(n == 4);
  CHECK(value[0] == 1 && at[0] == 2);
  CHECK(value[1] == 3 && at[1] == 4);
  CHECK(value[2] == 5 && at[2] == 4);
  CHECK(value[3] == 6 && at[3] == 4);
  PASS("apt_notify");
  for (;;) vb_wait(vb_done);
}
