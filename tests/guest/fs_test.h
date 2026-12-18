// Helpers for programs that talk to the file system service "fs:USER" through srv:
// 3dbrew "FS:InitializeWithSdkVersion"
// (https://www.3dbrew.org/wiki/FS:InitializeWithSdkVersion), "FS:SetPriority"
// (https://www.3dbrew.org/wiki/FS:SetPriority) and "SRV:GetServiceHandle"
// (https://www.3dbrew.org/wiki/SRV:GetServiceHandle). Header only.
#ifndef TESTS_GUEST_FS_TEST_H
#define TESTS_GUEST_FS_TEST_H

#include "guest_test.h"

// ConnectToPort "srv:" and GetServiceHandle "fs:USER" with length 7; returns the session handle.
// GetServiceHandle puts the 8-byte name in words 1-2 and its length in word 3.
static inline uint32_t fs_session(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  CHECK(c.r[0] == 0);
  CHECK(c.r[1] != 0);

  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;  // GetServiceHandle
  cmd[1] = 0x553A7366u;  // "fs:U"
  cmd[2] = 0x00524553u;  // "SER"
  cmd[3] = 7;            // length of "fs:USER"
  cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);    // SendSyncRequest
  CHECK(r.r[0] == 0);
  CHECK(cmd[1] == 0);    // result code
  const uint32_t fs = cmd[3];
  CHECK(fs != 0 && fs != c.r[1]);
  return fs;
}

// Send the request in t_cmd() to a fs:USER session; the reply is read back from t_cmd().
static inline void fs_send(uint32_t session) {
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);    // SendSyncRequest
  CHECK(r.r[0] == 0);
}

#endif  // TESTS_GUEST_FS_TEST_H
