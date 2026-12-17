// Helpers for programs that talk to the network daemon manager "ndm:u" through srv:
// (3dbrew "NDM Services", https://www.3dbrew.org/wiki/NDM_Services).
#ifndef TESTS_GUEST_NDM_TEST_H
#define TESTS_GUEST_NDM_TEST_H

#include "guest_test.h"

// ConnectToPort "srv:" and GetServiceHandle "ndm:u" with length 5; returns the session handle.
// GetServiceHandle puts the 8-byte name in words 1-2 and its length in word 3
// (3dbrew "SRV:GetServiceHandle", https://www.3dbrew.org/wiki/SRV:GetServiceHandle).
static inline uint32_t ndm_open_session(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  CHECK(c.r[0] == 0);
  CHECK(c.r[1] != 0);

  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;  // GetServiceHandle
  cmd[1] = 0x3A6D646Eu;  // "ndm:"
  cmd[2] = 0x00000075u;  // "u"
  cmd[3] = 5;            // length of "ndm:u"
  cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);    // SendSyncRequest
  CHECK(r.r[0] == 0);
  CHECK(cmd[1] == 0);    // result code
  return cmd[3];         // the session handle
}

// Send one ndm:u request with a header and a single word after it. Words from cmd[2] on are left
// as the caller put them, so a test can see whether the reply writes beyond the result.
static inline void ndm_request(uint32_t session, uint32_t header, uint32_t word1) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header;
  cmd[1] = word1;
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);    // SendSyncRequest
  CHECK(r.r[0] == 0);
}

// The three commands in this import, with their request headers
// (3dbrew "NDM Services", https://www.3dbrew.org/wiki/NDM_Services).
static inline void ndm_suspend_scheduler(uint32_t session, uint32_t word1) {
  ndm_request(session, 0x00080040u, word1);
}
static inline void ndm_override_default_daemons(uint32_t session, uint32_t mask) {
  ndm_request(session, 0x00140040u, mask);
}
static inline void ndm_suspend_daemons(uint32_t session, uint32_t mask) {
  ndm_request(session, 0x00060040u, mask);
}

#endif  // TESTS_GUEST_NDM_TEST_H
