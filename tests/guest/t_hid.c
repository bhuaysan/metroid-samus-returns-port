#include "hid_test.h"

// hid:USER GetIPCHandles: result 0, the descriptor for six copied handles, a memory block and
// five events (3dbrew "HID:GetIPCHandles"); the test maps the block at 0x10002000 with
// permission 1 (read-only) and it reads as zeros: no button, no touch (3dbrew "HID Shared
// Memory", layout ASSUMPTION in runtime/hle/ipc_hid.cpp). Then EnableAccelerometer and
// EnableGyroscopeLow: header and result 0.
void test_main(void) {
  const uint32_t hid = hid_session();
  uint32_t* cmd = t_cmd();
  for (int i = 0; i < 10; ++i) cmd[i] = 0xA5A5A5A5u;
  CHECK(hid_ipc_handles(hid) == 0);
  CHECK(cmd[0] == 0x000A0047u && cmd[1] == 0);        // header, result 0
  CHECK(cmd[2] == 0x14000000u);                       // six handles, copied
  CHECK(cmd[9] == 0xA5A5A5A5u);                       // nothing beyond the reply
  uint32_t h[6];
  for (int i = 0; i < 6; ++i) h[i] = cmd[3 + i];
  for (int i = 0; i < 6; ++i)
    for (int j = i + 1; j < 6; ++j) CHECK(h[i] != 0 && h[i] != h[j]);
  for (int i = 1; i < 6; ++i) {                       // words 4-8: events (ClearEvent takes
    struct Regs e = {{h[i], 0, 0, 0, 0, 0}};          // only an event)
    svc_call(0x19, &e);
    CHECK(e.r[0] == 0);
  }
  CHECK(hid_map(h[0], 1) == 0);                       // word 3: the block, read-only
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  for (int i = 0; i < 0x400; ++i) CHECK(shared[i] == 0);   // the page: all sections zero
  cmd[0] = 0x00110000u;                               // EnableAccelerometer
  CHECK(hid_send(hid) == 0);
  CHECK(cmd[0] == 0x00110040u && cmd[1] == 0);
  cmd[0] = 0x00130000u;                               // EnableGyroscopeLow
  CHECK(hid_send(hid) == 0);
  CHECK(cmd[0] == 0x00130040u && cmd[1] == 0);
  CHECK(shared[0x1C / 4] == 0 && shared[0x10C / 4] == 0);  // still nothing written
  PASS("hid");
}
