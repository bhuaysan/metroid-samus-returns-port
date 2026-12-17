// Raw requests to cfg:u for the programs that send one wrong word. Header only; every function
// is static inline.
#ifndef TESTS_GUEST_CFG_GUARD_TEST_H
#define TESTS_GUEST_CFG_GUARD_TEST_H
#include "guest_test.h"

static inline uint32_t cfg_guard_session(void) {      // GetServiceHandle("cfg:u")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A676663u; cmd[2] = 0xFFFFFF75u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return cmd[3];
}
// A request with the header and the four words as given: header, size, block, descriptor,
// buffer. The reply is in t_cmd()[0..1].
static inline void cfg_guard_send(uint32_t cfg, uint32_t header, uint32_t size, uint32_t id,
                                  uint32_t desc, uint32_t to) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header; cmd[1] = size; cmd[2] = id; cmd[3] = desc; cmd[4] = to;
  struct Regs r = {{cfg, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
}
#endif  // TESTS_GUEST_CFG_GUARD_TEST_H
