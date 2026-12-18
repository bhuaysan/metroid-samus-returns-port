// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// Once the game has asked for EnableGyroscopeLow, every frame's HID update signals the fourth
// event of GetIPCHandles, "signaled by HID-module, when the sharedmem gyroscope state was
// updated" (3dbrew "HID:GetIPCHandles", word 7). Before EnableGyroscopeLow the event stays
// clear; after DisableGyroscopeLow (3dbrew "HID:DisableGyroscopeLow", request 0x00140000, reply
// header and result) too. Without an input source the gyroscope's update needs none, and with
// no turn it writes two 0 entries a pair (3dbrew "HID Shared Memory" +0x158: index +0x10 1, 3,
// 5, ..., the tick +0 stamped when entry 0 is written, the entries 0); the rest of the block
// stays 0. After Disable the section stays as it was.
static uint32_t gyro_event, gyro_done;
static volatile uint32_t woken;
static uint64_t gyro_stack[256];

static void gyro_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(gyro_event);                              // ONESHOT: the wait clears it
    woken = woken + 1;
    struct Regs s = {{gyro_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: main runs
  }
}

static uint32_t poll(uint32_t h) {                    // WaitSynchronizationN, timeout 0
  struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  gyro_event = t_cmd()[7];
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  for (uint32_t k = 1; k <= 2; ++k) {                 // frames 1 and 2: not enabled
    CHECK(vb_wait(vb_done) == 0);
    CHECK(poll(gyro_event) == 0x09401BFEu);           // the event is clear
  }
  t_cmd()[0] = 0x00130000u;                           // EnableGyroscopeLow
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00130040u && t_cmd()[1] == 0);
  CHECK(poll(gyro_event) == 0x09401BFEu);             // signalled at the next frame, not now
  gyro_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)gyro_thread, 0, (uint32_t)(gyro_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread; it runs and waits
  CHECK(t.r[0] == 0);
  for (uint32_t k = 0; k < 5; ++k) {                  // frames 3 to 7: one signal each
    CHECK(vb_wait(gyro_done) == 0);
    CHECK(woken == k + 1);
    const volatile uint32_t* gyro = shared + 0x158 / 4;
    CHECK(gyro[0x10 / 4] == 2 * k + 1);               // two entries a pair, the last index
    CHECK(gyro[0] != 0 && gyro[2] == 0 && gyro[3] == 0);   // entry 0 at frame 3: its tick, none before
    for (int i = 0; i < 0x158 / 4; ++i) CHECK(shared[i] == 0);   // PAD, touch, accel: none
    for (int i = (0x158 + 0x18) / 4; i < 0x400; ++i) CHECK(shared[i] == 0);   // entries 0, after 0
  }
  for (int i = 0; i < 10; ++i) t_cmd()[i] = 0xA5A5A5A5u;
  t_cmd()[0] = 0x00140000u;                           // DisableGyroscopeLow
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00140040u && t_cmd()[1] == 0);
  CHECK(t_cmd()[2] == 0xA5A5A5A5u);                   // nothing beyond the reply
  struct Regs c = {{vb_done, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);                                 // ClearEvent: frame 7's signal is old
  for (uint32_t k = 0; k < 2; ++k) {                  // frames 8 and 9: no signal
    CHECK(vb_wait(vb_done) == 0);
    CHECK(poll(gyro_done) == 0x09401BFEu);            // the waiter was not woken
    CHECK(woken == 5);
    CHECK(shared[(0x158 + 0x10) / 4] == 9);           // the index stays
  }
  PASS("hid_gyro_event");
  for (;;) vb_wait(vb_done);                          // frame 10, then END
}
