// Shared setup for the APT:A programs: the request the game sends, with every word the
// handler checks given by the caller. Header only.
#ifndef TESTS_GUEST_APT_TEST_H
#define TESTS_GUEST_APT_TEST_H
#include "guest_test.h"

static inline uint32_t apt_session(void) {            // GetServiceHandle("APT:A")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return cmd[3];
}
// AppletUtility: utility id, input and output sizes, the input descriptor (word 4), the input
// pointer (word 5) and the output descriptor (+0x100).
static inline void apt_utility(uint32_t apt, uint32_t id, uint32_t in_size, uint32_t out_size,
                               uint32_t in_desc, uint32_t in_ptr, uint32_t out_desc) {
  static uint8_t out[4];
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x004B00C2u; cmd[1] = id; cmd[2] = in_size; cmd[3] = out_size;
  cmd[4] = in_desc; cmd[5] = in_ptr;
  cmd[0x40] = out_desc; cmd[0x41] = (uint32_t)out;
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
}
#endif  // TESTS_GUEST_APT_TEST_H
