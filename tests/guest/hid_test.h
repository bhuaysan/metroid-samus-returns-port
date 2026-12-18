// Shared setup for the programs that talk to hid:USER: each step is the request the game sends.
// Header only; every function is static inline.
#ifndef TESTS_GUEST_HID_TEST_H
#define TESTS_GUEST_HID_TEST_H
#include "guest_test.h"

static inline uint32_t hid_send(uint32_t hid) {       // svc 0x32 SendSyncRequest; the result
  struct Regs r = {{hid, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
static inline uint32_t hid_session(void) {            // GetServiceHandle("hid:USER")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A646968u; cmd[2] = 0x52455355u; cmd[3] = 8; cmd[4] = 0;
  hid_send(c.r[1]);
  return cmd[3];
}
static inline uint32_t hid_ipc_handles(uint32_t hid) {   // GetIPCHandles; the reply is in
  t_cmd()[0] = 0x000A0000u;                              // t_cmd()[0..8]
  return hid_send(hid);
}
// MapMemoryBlock at the test address 0x10002000 in MapMemoryBlock's shared-block area
// (runtime/hle/svc_memory.cpp); the tests pass permission 1 (read-only).
static inline uint32_t hid_map(uint32_t block, uint32_t permission) {
  struct Regs m = {{block, 0x10002000u, permission, 0x10000000u, 0, 0}};   // other: DONTCARE
  svc_call(0x1F, &m);
  return m.r[0];
}
#endif  // TESTS_GUEST_HID_TEST_H
