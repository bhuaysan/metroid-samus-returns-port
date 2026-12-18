// Shared requests for the y2r:u programs (runtime/hle/ipc_y2r.cpp; 3dbrew "Camera Services" and
// the Y2R command pages, listed in docs/reference/SOURCES.md). Header only; every function is
// static inline.
#ifndef TESTS_GUEST_Y2R_TEST_H
#define TESTS_GUEST_Y2R_TEST_H
#include "guest_test.h"

static inline uint32_t y2r_session(void) {            // GetServiceHandle("y2r:u")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A723279u; cmd[2] = 0x00000075u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return cmd[3];
}
static inline uint32_t y2r_word(uint32_t y2r, uint32_t header, uint32_t word) {   // one word
  uint32_t* cmd = t_cmd();
  cmd[0] = header;
  cmd[1] = word;
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
// SetSendingY/U/V, SetReceiving: address, size, unit, gap; this process's own handle.
static inline uint32_t y2r_transfer(uint32_t y2r, uint32_t header, uint32_t addr, uint32_t size,
                                    uint32_t unit, uint32_t gap) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header; cmd[1] = addr; cmd[2] = size; cmd[3] = unit; cmd[4] = gap;
  cmd[5] = 0; cmd[6] = 0xFFFF8001u;
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
// A conversion's settings for a w x h picture.
static inline void y2r_settings(uint32_t y2r, uint32_t w, uint32_t h) {
  const uint32_t words[][2] = {{0x00010040u, 1}, {0x00030040u, 1}, {0x00050040u, 0},
                               {0x00070040u, 1}, {0x001A0040u, w}, {0x001C0040u, h},
                               {0x00200040u, 2}, {0x00220040u, 0xFF}};
  for (unsigned i = 0; i < sizeof words / sizeof words[0]; ++i)
    CHECK(y2r_word(y2r, words[i][0], words[i][1]) == 0 && t_cmd()[1] == 0);
}
#endif  // TESTS_GUEST_Y2R_TEST_H
