// frames: 6
#include "apt_home_test.h"

// One VBlank pair's idle signals at most five events (threads.cpp idle_vblank, its array
// input[kHidFrameEvents]): the script's "3 HOME" (f_hid_five_events.input) puts APT's
// notification event first, then HID's PAD and touch events and, with the accelerometer and the
// gyroscope enabled, their events last (3dbrew "HID:GetIPCHandles", words 4-7). A reader waits on
// HID's four events in turn and counts the frames; a second thread (priority 0x2F, below the
// reader's 0x18) waits on APT's notification and notes the reader's count. In pair 3 all five
// come: the reader counts pair 3 first, the notification is noted at 3, and the reader counts
// every pair (4 after pair 4).
static uint32_t ev[4];
static volatile uint32_t frames, notified_at, notified_value, notified_n;
static uint64_t reader_stack[256], apt_stack[256];

static void reader(uint32_t arg) {                    // HID's PAD, touch, accelerometer, gyroscope
  (void)arg;
  for (;;) {
    vb_wait(ev[0]);
    vb_wait(ev[1]);
    vb_wait(ev[2]);
    vb_wait(ev[3]);
    frames = frames + 1;
  }
}

static void notified(uint32_t arg) {                  // APT's notification event
  (void)arg;
  for (;;) {
    vb_wait(ah_notification);
    ah_clear(ah_notification);                        // STICKY: cleared by the game
    uint32_t* cmd = t_cmd();
    cmd[0] = 0x000B0040u; cmd[1] = 0x300;             // InquireNotification
    CHECK(ah_send() == 0);
    CHECK(cmd[0] == 0x000B0080u && cmd[1] == 0);
    notified_value = cmd[2];
    notified_at = frames;
    notified_n = notified_n + 1;
    cmd[0] = 0x003E0080u; cmd[1] = 0x300; cmd[2] = 0; // ReplySleepQuery REPLY_REJECT
    CHECK(ah_send() == 0);
    CHECK(cmd[0] == 0x003E0040u && cmd[1] == 0);
  }
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  const uint32_t block = t_cmd()[3];
  ev[0] = t_cmd()[4], ev[1] = t_cmd()[5], ev[2] = t_cmd()[6], ev[3] = t_cmd()[7];
  CHECK(hid_map(block, 1) == 0);
  ah_apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // APT Initialize, as ah_setup does
  struct Regs q = {{ah_apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  CHECK(q.r[0] == 0 && cmd[1] == 0);
  ah_notification = cmd[3];
  cmd[0] = 0x00110000u;                               // EnableAccelerometer, before frame 1
  CHECK(hid_send(hid) == 0);
  CHECK(cmd[0] == 0x00110040u && cmd[1] == 0);
  cmd[0] = 0x00130000u;                               // EnableGyroscopeLow, before frame 1
  CHECK(hid_send(hid) == 0);
  CHECK(cmd[0] == 0x00130040u && cmd[1] == 0);
  struct Regs t = {{0x18, (uint32_t)reader, 0, (uint32_t)(reader_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  CHECK(t.r[0] == 0);
  struct Regs a = {{0x2F, (uint32_t)notified, 0, (uint32_t)(apt_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &a);
  CHECK(a.r[0] == 0);
  const volatile uint32_t* accel = (const volatile uint32_t*)0x10002000u + 0x108 / 4;
  for (uint32_t k = 1; k <= 4; ++k) {
    CHECK(vb_wait(vb_done) == 0);
    CHECK(accel[0x10 / 4] == k - 1);                  // the accelerometer wrote pair k
  }
  CHECK(frames == 4);                                 // the reader got all four of HID's events
  CHECK(notified_n == 1);                             // HOME came once, in pair 3
  CHECK(notified_value == 1 && notified_at == 3);     // HOME_BUTTON_1, in pair 3
  PASS("hid_five_events");
  for (;;) vb_wait(vb_done);                          // frames 5 and 6, then END
}
