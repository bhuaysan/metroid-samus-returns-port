// frames: 16
#include "hid_test.h"
#include "transfer_test.h"

// The accelerometer's update and event with an input source: over more than eight updates and
// across DisableAccelerometer and a second EnableAccelerometer.
// tests/guest/f_hid_accel_script.input holds A from frame 1 on, so the PAD section is written
// every frame. 3dbrew "HID Shared Memory", offset 0x108: the index of the entry written last,
// "When updating the array when the index is already 7, the index is reset to 0"; the section is
// 0x50 bytes, the gyroscope's at 0x158 stays as it was (0: GetIPCHandles' fresh block).
// "HID:GetIPCHandles", word 6: the event "signaled by HID-module, when the sharedmem
// accelerometer state was updated".
static uint32_t accel_event, accel_done;
static uint64_t accel_stack[256];

static void accel_thread(uint32_t arg) {             // waits on the accelerometer event
  (void)arg;
  for (;;) {
    vb_wait(accel_event);
    struct Regs s = {{accel_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: main runs
  }
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  accel_event = t_cmd()[6];
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  const volatile uint32_t* accel = shared + 0x108 / 4;
  accel_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)accel_thread, 0, (uint32_t)(accel_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread; it runs and waits
  CHECK(t.r[0] == 0);
  t_cmd()[0] = 0x00110000u;                           // EnableAccelerometer
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00110040u && t_cmd()[1] == 0);
  uint64_t before = 0;
  for (uint32_t k = 0; k < 10; ++k) {                 // frames 1 to 10
    CHECK(vb_wait(accel_done) == 0);                  // the accelerometer's event woke it
    CHECK(shared[0x1C / 4] == 1);                     // the script's A: the input path ran
    const uint64_t now = accel[0] | (uint64_t)accel[1] << 32;
    CHECK(now > before);
    CHECK(accel[2] == (uint32_t)before && accel[3] == (uint32_t)(before >> 32));
    CHECK(accel[0x10 / 4] == k % 8);                  // 0 to 7, then 0 again
    for (int i = 0x20 / 4; i < 0x50 / 4; ++i) CHECK(accel[i] == 0);    // X, Y, Z of every entry
    for (int i = 0x158 / 4; i < 0x400; ++i) CHECK(shared[i] == 0);     // gyroscope and after
    before = now;
  }
  t_cmd()[0] = 0x00120000u;                           // DisableAccelerometer
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00120040u && t_cmd()[1] == 0);
  struct Regs c = {{vb_done, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);                                 // ClearEvent: frame 10's signal is old
  for (uint32_t k = 0; k < 2; ++k) {                  // frames 11 and 12: no update, no signal
    CHECK(vb_wait(vb_done) == 0);
    CHECK(accel[0] == (uint32_t)before && accel[1] == (uint32_t)(before >> 32));
    uint32_t h = accel_done;
    struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};  // WaitSynchronizationN, timeout 0
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0x09401BFEu);                     // the waiter was not woken
  }
  t_cmd()[0] = 0x00110000u;                           // EnableAccelerometer again
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00110040u && t_cmd()[1] == 0);
  CHECK(vb_wait(accel_done) == 0);                    // frame 13: updated and signalled again
  const uint64_t now = accel[0] | (uint64_t)accel[1] << 32;
  CHECK(now > before);
  CHECK(accel[2] == (uint32_t)before && accel[3] == (uint32_t)(before >> 32));
  for (int i = 0x158 / 4; i < 0x400; ++i) CHECK(shared[i] == 0);
  PASS("hid_accel_script");
  for (;;) vb_wait(vb_done);                          // frames 14 to 16, then END
}
