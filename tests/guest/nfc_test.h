// Helpers for programs that talk to the NFC service "nfc:u" through srv: (3dbrew "NFC
// Services", https://www.3dbrew.org/wiki/NFC_Services).
#ifndef TESTS_GUEST_NFC_TEST_H
#define TESTS_GUEST_NFC_TEST_H

#include "guest_test.h"

// ConnectToPort "srv:" and GetServiceHandle "nfc:u" with length 5; returns the session handle.
static inline uint32_t nfc_open_session(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  CHECK(c.r[0] == 0);
  CHECK(c.r[1] != 0);

  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;  // GetServiceHandle
  cmd[1] = 0x3A63666Eu;  // "nfc:"
  cmd[2] = 0x00000075u;  // "u"
  cmd[3] = 5;            // length of "nfc:u"
  cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);    // SendSyncRequest
  CHECK(r.r[0] == 0);
  CHECK(cmd[1] == 0);    // result code
  return cmd[3];         // the session handle
}

// Send one nfc:u request with a header and a single word after it.
static inline void nfc_request(uint32_t session, uint32_t header, uint32_t word1) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header;
  cmd[1] = word1;
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);    // SendSyncRequest
  CHECK(r.r[0] == 0);
}

#endif  // TESTS_GUEST_NFC_TEST_H
