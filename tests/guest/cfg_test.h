// Helpers for programs that talk to cfg:u through srv:
// 3dbrew "SRV:GetServiceHandle" (https://www.3dbrew.org/wiki/SRV:GetServiceHandle),
// "CfgS:GetConfigInfoBlk2" (https://www.3dbrew.org/wiki/CfgS:GetConfigInfoBlk2) and
// "IPC" (https://www.3dbrew.org/wiki/IPC). Header only.
#ifndef TESTS_GUEST_CFG_TEST_H
#define TESTS_GUEST_CFG_TEST_H
#include "guest_test.h"

static inline uint32_t cfg_send(uint32_t cfg) {       // svc 0x32 SendSyncRequest; the result
  struct Regs r = {{cfg, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
static inline uint32_t cfg_session(void) {            // GetServiceHandle("cfg:u")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();                            // the bytes after the 5-byte name are
  cmd[0] = 0x00050100u; cmd[1] = 0x3A676663u; cmd[2] = 0xFFFFFF75u; cmd[3] = 5; cmd[4] = 0;
  cfg_send(c.r[1]);                                   // leftovers, as in the game's request
  return cmd[3];
}
// GetConfigInfoBlk2 as the game sends it: size, block, (size << 4) | 12, the buffer. The reply
// is in t_cmd()[0..1].
static inline uint32_t cfg_get_block(uint32_t cfg, uint32_t id, uint32_t size, uint32_t to) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010082u; cmd[1] = size; cmd[2] = id; cmd[3] = (size << 4) | 12; cmd[4] = to;
  return cfg_send(cfg);
}
#endif  // TESTS_GUEST_CFG_TEST_H
