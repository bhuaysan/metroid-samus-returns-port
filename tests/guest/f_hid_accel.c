// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// Once the game has asked for EnableAccelerometer, every frame's HID update writes the
// accelerometer section at HID shared memory +0x108 (3dbrew "HID Shared Memory": the tick of
// this update and the one before, the index 0, 1, ... of the entry written last, the raw entry
// left 0, the entries of three s16, here 0: no sensor) and signals the third event of
// GetIPCHandles, "signaled by HID-module, when the sharedmem accelerometer state was updated"
// (3dbrew "HID:GetIPCHandles", word 6). Before EnableAccelerometer nothing is written and the
// event stays clear; after DisableAccelerometer neither, and what was written stays. Without an
// input source the accelerometer's update needs none, and the PAD section stays 0.
static uint32_t accel_event, accel_done;
static uint64_t accel_stack[256];

static void accel_thread(uint32_t arg) {             // waits on the accelerometer event in small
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
  for (uint32_t k = 1; k <= 2; ++k) {                 // frames 1 and 2: not enabled
    CHECK(vb_wait(vb_done) == 0);
    for (int i = 0; i < 0x400; ++i) CHECK(shared[i] == 0);
    uint32_t h = accel_event;
    struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};  // WaitSynchronizationN, timeout 0
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0x09401BFEu);                     // the event is clear
  }
  t_cmd()[0] = 0x00110000u;                           // EnableAccelerometer
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00110040u && t_cmd()[1] == 0);
  CHECK(accel[0] == 0 && accel[1] == 0);              // written at the next frame, not now
  accel_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)accel_thread, 0, (uint32_t)(accel_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread; it runs and waits
  CHECK(t.r[0] == 0);
  uint64_t before = 0;
  for (uint32_t k = 0; k < 5; ++k) {                  // frames 3 to 7
    CHECK(vb_wait(accel_done) == 0);                  // the accelerometer's event woke it
    const uint64_t now = accel[0] | (uint64_t)accel[1] << 32;
    CHECK(now > before);
    CHECK(accel[2] == (uint32_t)before && accel[3] == (uint32_t)(before >> 32));
    CHECK(accel[0x10 / 4] == k);                      // the index of the entry written last
    CHECK(accel[0x18 / 4] == 0 && (accel[0x1C / 4] & 0xFFFFu) == 0);   // the raw entry
    for (int i = 0x20 / 4; i < 0x50 / 4; ++i) CHECK(accel[i] == 0);    // X, Y, Z of every entry
    for (int i = 0; i < 0x108 / 4; ++i) CHECK(shared[i] == 0);         // PAD, touch: no input
    for (int i = 0x158 / 4; i < 0x400; ++i) CHECK(shared[i] == 0);     // gyroscope and after
    before = now;
  }
  t_cmd()[0] = 0x00120000u;                           // DisableAccelerometer
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00120040u && t_cmd()[1] == 0);
  struct Regs c = {{vb_done, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);                                 // ClearEvent: frame 7's signal is old
  for (uint32_t k = 0; k < 2; ++k) {                  // frames 8 and 9: no update, no signal
    CHECK(vb_wait(vb_done) == 0);
    CHECK(accel[0] == (uint32_t)before && accel[1] == (uint32_t)(before >> 32));
    CHECK(accel[0x10 / 4] == 4);
    uint32_t h = accel_done;
    struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};  // WaitSynchronizationN, timeout 0
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0x09401BFEu);                     // the waiter was not woken
  }
  PASS("hid_accel");
  for (;;) vb_wait(vb_done);                          // frame 10, then END
}
