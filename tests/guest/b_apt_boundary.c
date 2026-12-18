// frames: 30
#include "apt_home_test.h"

// The app's HOME and SLEEP reach APT through the boundary's app_event word
// (runtime/shared/boundary.h, "System events"), taken in the idle of a VBlank pair where the
// script's HOME and SLEEP lines are (ipc_hid.cpp, hid_input_frame), and held while APT cannot
// take a notification (ipc_apt.cpp, apt_can_notify). tests/guest/run.sh runs this program under
// tests/boundary/t_input live, which writes the events (b_ programs are run only there):
//   home        HOME before the guest starts;
//   sleep       SLEEP before the guest starts;
//   both        HOME, then SLEEP, before the guest starts: the newer one is the one taken;
//   again       HOME before the guest starts, and HOME again once the app has read frame 6,
//               while this program is still on its way to the Home Menu.
// Main initializes APT only at pair 2 and receives the start parameter a pair later, so an event
// written before the start is held until then (main checks that the notification event is not
// signalled in between). A thread like the game's APT thread takes each notification and answers
// as the game does: after HOME_BUTTON_1 (1) it waits 8 pairs, then PrepareToJumpToHomeMenu and
// JumpToHomeMenu, waits for the resume event and receives the Home Menu's wake-up (11,
// COMMAND_WAKEUP_BY_PAUSE); after SLEEP_QUERY (3) REPLY_ACCEPT, after SLEEP_ACCEPTED (5)
// ReplySleepNotificationComplete, then SLEEP_AWAKE (6). The values in their order are printed as
// "debug: apt_boundary <v> <v> ..." for run.sh to compare.
static volatile uint32_t frame, n, value[8];
static uint32_t tick;
static uint64_t stack[256];
static uint8_t param[0x10];

static void record(uint32_t v) {
  if (n < 8) value[n] = v;
  n = n + 1;
}

static void home(void) {
  const uint32_t from = frame;
  while (frame < from + 8) vb_wait(tick);             // still on the way: a second event waits
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x002B0000u;                               // PrepareToJumpToHomeMenu
  CHECK(ah_send() == 0 && cmd[1] == 0);
  ah_clear(ah_resume);
  cmd[0] = 0x002C0044u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0; cmd[4] = 2; cmd[5] = 0;
  CHECK(ah_send() == 0 && cmd[0] == 0x002C0040u && cmd[1] == 0);   // JumpToHomeMenu
  vb_wait(ah_resume);
  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 0x10;              // ReceiveParameter
  cmd[0x40] = (0x10u << 14) | 2; cmd[0x41] = (uint32_t)param;
  CHECK(ah_send() == 0 && cmd[1] == 0 && cmd[2] == 0x101);
  record(cmd[3]);
}

static void notified(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(ah_notification);
    ah_clear(ah_notification);
    uint32_t* cmd = t_cmd();
    cmd[0] = 0x000B0040u; cmd[1] = 0x300;             // InquireNotification
    CHECK(ah_send() == 0 && cmd[0] == 0x000B0080u && cmd[1] == 0);
    const uint32_t v = cmd[2];
    record(v);
    if (v == 1) {
      home();
    } else if (v == 3) {
      cmd[0] = 0x003E0080u; cmd[1] = 0x300; cmd[2] = 1;               // ReplySleepQuery ACCEPT
      CHECK(ah_send() == 0 && cmd[1] == 0);
    } else if (v == 5) {
      cmd[0] = 0x003F0040u; cmd[1] = 0x300;                           // ReplySleepNotificationComplete
      CHECK(ah_send() == 0 && cmd[1] == 0);
    }
  }
}

static char* put(char* p, uint32_t v) {
  char d[10];
  uint32_t k = 0;
  do d[k++] = (char)('0' + v % 10), v /= 10; while (v != 0);
  *p++ = ' ';
  while (k != 0) *p++ = d[--k];
  return p;
}

void test_main(void) {
  ah_setup(0);
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // CreateEvent ONESHOT: main's pair count
  CHECK(e.r[0] == 0);
  tick = e.r[1];
  while (frame < 2) {
    vb_wait(vb_done);
    frame = frame + 1;
  }
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  CHECK(ah_send() == 0 && cmd[1] == 0);
  ah_notification = cmd[3];
  ah_resume = cmd[4];
  // One more pair with the start parameter not yet received: APT cannot take a notification
  // (its start parameter is still waiting), so the event is still held and the notification
  // event not signalled: WaitSynchronizationN with timeout 0 times out (0x09401BFE).
  vb_wait(vb_done);
  frame = frame + 1;
  uint32_t h = ah_notification;
  struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};
  svc_call(0x25, &w);
  CHECK(w.r[0] == 0x09401BFEu);
  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 0x10;   // the start parameter
  cmd[0x40] = (0x10u << 14) | 2; cmd[0x41] = (uint32_t)param;
  CHECK(ah_send() == 0 && cmd[1] == 0 && cmd[3] == 1);
  struct Regs t = {{0x2F, (uint32_t)notified, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread
  CHECK(t.r[0] == 0);
  while (frame < 28) {
    vb_wait(vb_done);
    frame = frame + 1;
    struct Regs s = {{tick, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent
  }
  static char line[96] = "apt_boundary";
  char* p = line + 12;
  for (uint32_t i = 0; i < n && i < 8; ++i) p = put(p, value[i]);
  *p = 0;
  t_print(line);
  CHECK(n >= 1 && n <= 8);
  PASS("apt_boundary");
  for (;;) vb_wait(vb_done);
}
