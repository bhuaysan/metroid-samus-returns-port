// The input service "hid:USER": its shared memory block, five events and the sensor commands.
// Command headers: 3dbrew "HID Services" (https://www.3dbrew.org/wiki/HID_Services). Each
// command's reply: its own saved page. The shared memory layout (conditioned on System-version
// v4.4 - 9.0.0-20): 3dbrew "HID Shared Memory"
// (https://www.3dbrew.org/wiki/HID_Shared_Memory). All are listed in
// docs/reference/SOURCES.md. Only what this title asks for is answered.
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {

// GetIPCHandles' shared memory block and the five events, made by the first request. HID keeps
// one reference to each, so they live while HID does.
KObject* g_shared = nullptr;
KObject* g_events[5] = {};

// HID Shared Memory's saved page gives a size of 0x2B0 and the accelerometer at 0x108 and
// gyroscope at 0x158 only for System-version v4.4 - 9.0.0-20 (3dbrew "HID Shared Memory",
// https://www.3dbrew.org/wiki/HID_Shared_Memory).
// ASSUMPTION: this title uses that same layout, including its 0x2B0 size and the accelerometer
// and gyroscope offsets and field sizes below; the page conditions the layout on System-version
// v4.4 - 9.0.0-20, docs/titles/msr.md records only this title's kernel release 0x0234 and not
// its system version, and no site in this title's image has been checked; flips if this title's
// image or the device shows another shared-memory layout.
// ASSUMPTION: the block is 0x1000 bytes (one page); no saved page gives the block size; flips if
// a saved page or the game shows a block of another size.
constexpr uint32_t kSharedSize = 0x1000;

// GyroscopeLowCalibrateParam: nine s16 at offsets 0x0-0x10 in the page's order x, z, y, each a
// zero point, positive unit point and negative unit point (3dbrew "HID:GetGyroscopeLowCalibrateParam",
// https://www.3dbrew.org/wiki/HID:GetGyroscopeLowCalibrateParam). Reply words 2-6 (20 bytes)
// hold them and a zero padding halfword.
// ASSUMPTION: the values are zero point 0 and unit points +468/-468 on each axis, with the last
// halfword zero; the saved page gives the layout only, and no site in this title's image has
// been checked; flips if this title's image or the device gives other values.
constexpr int16_t kUnitPoint = 468;
constexpr int16_t kCalibrate[10] = {0, kUnitPoint, -kUnitPoint, 0, kUnitPoint, -kUnitPoint,
                                    0, kUnitPoint, -kUnitPoint, 0};

// GetGyroscopeLowRawToDpsCoefficient's word 2 is a 32-bit float (3dbrew
// "HID:GetGyroscopeLowRawToDpsCoefficient",
// https://www.3dbrew.org/wiki/HID:GetGyroscopeLowRawToDpsCoefficient); 0x3F800000 is 1.0f.
// ASSUMPTION: its value is 1.0f; the saved page gives no value and no site in this title's
// image has been checked; flips if this title's image or the device gives another coefficient.
constexpr uint32_t kRawToDpsBits = 0x3F800000u;

// Sensor flags from Enable/DisableAccelerometer and Enable/DisableGyroscopeLow, and how many
// sensor entries were written so far (the index into each ring).
bool g_accel_on = false;
uint32_t g_accel_updates = 0;
bool g_gyro_on = false;
uint32_t g_gyro_entries = 0;
// The turn carried between gyroscope updates. EnableGyroscopeLow drops it; with no input source
// no turn is taken, so it stays zero here.
double g_gyro_carry[3] = {};

// events[n] = event, within the caller's kHidFrameEvents (hid_input_frame): n + 1.
uint32_t put_event(KObject** events, uint32_t n, KObject* event) {
  if (n >= kHidFrameEvents)
    hle_stop("HID: more than %u events to signal at one VBlank pair", unsigned(kHidFrameEvents));
  events[n] = event;
  return n + 1;
}

}  // namespace

// The per-frame HID update at a VBlank pair, called by threads.cpp with the scheduler's lock held
// and no guest thread running. With no mapped shared block it writes nothing and returns no
// event. Without an input source it writes no PAD or touch section. With the accelerometer or
// the gyroscope enabled it writes that sensor's update and returns its event, in that order.
uint32_t hid_input_frame(uint32_t frame, uint64_t ticks, KObject** events) {
  (void)frame;
  if (g_shared == nullptr || g_shared->b == 0) return 0;
  uint32_t n = 0;
  if (!g_accel_on && !g_gyro_on) return n;
  uint8_t* block = reinterpret_cast<uint8_t*>(g_shared->b);
  if (mprotect(block, kSharedSize, PROT_READ | PROT_WRITE) != 0)
    hle_stop("HID input: mprotect");
  if (g_accel_on) {
    // HID Shared Memory, offset 0x108 (under the layout ASSUMPTION above): +0 the tick of this
    // update, +8 the one before, +0x10 the index of the entry written last, +0x20 eight entries
    // of three s16 (X, Y, Z), zero without an accelerometer (3dbrew "HID Shared Memory",
    // https://www.3dbrew.org/wiki/HID_Shared_Memory).
    uint8_t* accel = block + 0x108;
    const uint32_t index = g_accel_updates++ % 8;
    memcpy(accel + 0x8, accel, 8);
    memcpy(accel, &ticks, 8);
    const int16_t zero[3] = {};
    memcpy(accel + 0x20 + 6 * index, zero, 6);
    memcpy(accel + 0x10, &index, 4);
  }
  if (g_gyro_on) {
    // HID Shared Memory, offset 0x158 (under the layout ASSUMPTION above): +0 the tick of the
    // write of entry 0, +8 the one before, +0x10 the index of the entry written last, +0x20 32
    // entries of three s16; with no turn each frame writes two zero entries (3dbrew "HID Shared
    // Memory", https://www.3dbrew.org/wiki/HID_Shared_Memory).
    uint8_t* gyro = block + 0x158;
    const int16_t zero[3] = {};
    uint32_t index = 0;
    for (int i = 0; i < 2; ++i) {
      index = g_gyro_entries++ % 32;
      if (index == 0) {
        memcpy(gyro + 0x8, gyro, 8);
        memcpy(gyro, &ticks, 8);
      }
      memcpy(gyro + 0x20 + 6 * index, zero, 6);
    }
    memcpy(gyro + 0x10, &index, 4);
  }
  if (mprotect(block, kSharedSize, PROT_READ) != 0) hle_stop("HID input: mprotect");
  if (g_accel_on) n = put_event(events, n, g_events[2]);
  if (g_gyro_on) n = put_event(events, n, g_events[3]);
  return n;
}

void hid_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x000A0000: {  // GetIPCHandles (3dbrew "HID:GetIPCHandles",
                        // https://www.3dbrew.org/wiki/HID:GetIPCHandles): no request words;
                        // header, result, the shared memory block and five events. Word 2 is
                        // the copy descriptor 0x14000000: ((6 - 1) << 26), six handles copied
                        // (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC).
      if (g_shared != nullptr) hle_stop("GetIPCHandles twice");
      g_shared = object_new(ObjKind::memory_block);
      g_shared->a = kSharedSize;
      // ASSUMPTION: the block is read-only (KObject::c = 1) for the game; the saved page does
      // not give its permission; flips if a saved page or the game maps it writable.
      g_shared->c = 1;
      object_retain(g_shared);
      cmd[0] = ipc_header(0xA, 1, 7);
      cmd[1] = 0;
      cmd[2] = 0x14000000;
      cmd[3] = handle_open(g_shared);
      for (int i = 0; i < 5; ++i) {
        g_events[i] = object_new(ObjKind::event);
        // ASSUMPTION: the events are clear ONESHOT events; the saved page names only what
        // signals them; flips if a saved page or the game shows another reset type or state.
        g_events[i]->a = kResetOneshot;
        object_retain(g_events[i]);
        cmd[4 + i] = handle_open(g_events[i]);
      }
      return;
    }
    case 0x00110000:  // EnableAccelerometer (3dbrew "HID:EnableAccelerometer",
                      // https://www.3dbrew.org/wiki/HID:EnableAccelerometer): no request words;
                      // header and result.
      g_accel_on = true;
      cmd[0] = ipc_header(0x11, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00120000:  // DisableAccelerometer (3dbrew "HID:DisableAccelerometer",
                      // https://www.3dbrew.org/wiki/HID:DisableAccelerometer)
      g_accel_on = false;
      cmd[0] = ipc_header(0x12, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00130000:  // EnableGyroscopeLow (3dbrew "HID:EnableGyroscopeLow",
                      // https://www.3dbrew.org/wiki/HID:EnableGyroscopeLow)
      g_gyro_on = true;
      for (double& r : g_gyro_carry) r = 0;
      cmd[0] = ipc_header(0x13, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00140000:  // DisableGyroscopeLow (3dbrew "HID:DisableGyroscopeLow",
                      // https://www.3dbrew.org/wiki/HID:DisableGyroscopeLow)
      g_gyro_on = false;
      cmd[0] = ipc_header(0x14, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00150000:  // GetGyroscopeLowRawToDpsCoefficient, no request words; header, result,
                      // word 2 the float coefficient.
      cmd[0] = ipc_header(0x15, 2, 0);
      cmd[1] = 0;
      memcpy(&cmd[2], &kRawToDpsBits, 4);
      return;
    case 0x00160000:  // GetGyroscopeLowCalibrateParam, no request words; header, result, words
                      // 2-6 the parameters.
      cmd[0] = ipc_header(0x16, 6, 0);
      cmd[1] = 0;
      memcpy(&cmd[2], kCalibrate, sizeof kCalibrate);
      return;
    default:
      hle_stop("service hid:USER command 0x%08x", unsigned(cmd[0]));
  }
}
