// frames: 50
#include "apt_home_test.h"

// An app event that arrives while a sleep is on its way is held, not queued (ipc_apt.cpp,
// apt_can_notify), in each of the sleep's three stretches:
//   query    SLEEP_QUERY (3) taken, REPLY_ACCEPT not yet sent (g_sleep_query);
//   accepted SLEEP_ACCEPTED (5) taken, ReplySleepNotificationComplete not yet sent
//            (g_sleep_accepted);
//   awake    SLEEP_AWAKE (6) queued, InquireNotification not yet asked (g_notified 6).
// Unlike b_apt_boundary.c, the notification thread stays 8 VBlank pairs in each stretch, so a HOME
// the app writes after it read frame 7, 15 or 23 (tests/guest/run.sh, t_input live later=) falls
// into the query, accepted or awake stretch. The HOME is taken once the sleep is over, and the
// game's way through the Home Menu follows. Queued in a stretch, the HOME would meet one of APT's
// stops (ReplySleepQuery or ReplySleepNotificationComplete while a notification is queued, or a
// second notification while 6 is queued). The notification values in order are printed as
// "debug: apt_boundary <v> <v> ..."; the expected order is 3 5 6 1 11.
// The same program with --input-script and a "10 SLEEP" line, and HOME written by the app before
// the start, checks that with a script the app's event is not read at all: the values are 3 5 6
// and the guest names no app event.
static volatile uint32_t frame, n, value[8];
static uint32_t tick;
static uint64_t stack[256];
static uint8_t param[0x10];

static void record(uint32_t v) {
  if (n < 8) value[n] = v;
  n = n + 1;
}

static void stay(uint32_t pairs) {
  const uint32_t from = frame;
  while (frame < from + pairs) vb_wait(tick);
}

static void home(void) {
  stay(8);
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
      stay(8);                                        // the query stretch
      cmd = t_cmd();
      cmd[0] = 0x003E0080u; cmd[1] = 0x300; cmd[2] = 1;               // ReplySleepQuery ACCEPT
      CHECK(ah_send() == 0 && cmd[1] == 0);
    } else if (v == 5) {
      stay(8);                                        // the accepted stretch
      cmd = t_cmd();
      cmd[0] = 0x003F0040u; cmd[1] = 0x300;                           // ReplySleepNotificationComplete
      CHECK(ah_send() == 0 && cmd[1] == 0);
      stay(8);                                        // the awake stretch: 6 stays queued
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
  vb_wait(vb_done);
  frame = frame + 1;
  cmd[0] = 0x000D0080u; cmd[1] = 0x300; cmd[2] = 0x10;   // the start parameter
  cmd[0x40] = (0x10u << 14) | 2; cmd[0x41] = (uint32_t)param;
  CHECK(ah_send() == 0 && cmd[1] == 0 && cmd[3] == 1);
  struct Regs t = {{0x2F, (uint32_t)notified, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread
  CHECK(t.r[0] == 0);
  while (frame < 48) {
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
