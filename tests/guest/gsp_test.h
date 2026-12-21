// Shared setup for programs that talk to gsp::Gpu: each step sends one request over the
// service session and reads its reply from t_cmd(). Header only; every function is static inline.
#ifndef TESTS_GUEST_GSP_TEST_H
#define TESTS_GUEST_GSP_TEST_H
#include "guest_test.h"

static inline uint32_t gsp_session(void) {            // GetServiceHandle("gsp::Gpu")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707367u; cmd[2] = 0x7570473Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return cmd[3];
}
static inline void gsp_acquire(uint32_t gsp, uint32_t flag, uint32_t desc, uint32_t process) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00160042u; cmd[1] = flag; cmd[2] = desc; cmd[3] = process;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
}
static inline uint32_t gsp_new_event(void) {          // CreateEvent, ONESHOT
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  return e.r[1];
}
static inline uint32_t gsp_register(uint32_t gsp, uint32_t flags, uint32_t desc, uint32_t event) {
  uint32_t* cmd = t_cmd();                            // returns the shared memory block handle
  cmd[0] = 0x00130042u; cmd[1] = flags; cmd[2] = desc; cmd[3] = event;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return cmd[4];
}
static inline uint32_t gsp_map(uint32_t block) {      // map the GSP block at the shared window
  struct Regs m = {{block, 0x10000000u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);
  return m.r[0];
}
// A session with the rendering rights (if asked) and the shared memory mapped at 0x10000000.
static inline uint32_t gsp_mapped(int rights) {
  const uint32_t gsp = gsp_session();
  if (rights) gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_map(gsp_register(gsp, 1, 0, gsp_new_event()));
  return gsp;
}
static inline uint32_t gsp_trigger(uint32_t gsp) {    // TriggerCmdReqQueue; the result register
  t_cmd()[0] = 0x000C0000u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
// WriteHWRegs (mask 0) or WriteHWRegsWithMask: offset from 0x1EB00000, size, data and mask
// pointers, the two static buffer descriptors as sent. Returns the result register.
static inline uint32_t gsp_hwregs(uint32_t gsp, uint32_t offset, uint32_t size, const void* data,
                                  const void* mask, uint32_t desc0, uint32_t desc1) {
  uint32_t* cmd = t_cmd();
  cmd[0] = mask ? 0x00020084u : 0x00010082u;
  cmd[1] = offset; cmd[2] = size; cmd[3] = desc0; cmd[4] = (uint32_t)data;
  cmd[5] = desc1; cmd[6] = (uint32_t)mask;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
#define GSP_DESC0(size) (((size) << 14) | 2u)        // static buffer 0 (3dbrew "IPC")
#define GSP_DESC1(size) (((size) << 14) | 0x402u)    // static buffer 1
#define GSP_QUEUE ((volatile uint8_t*)0x10000800u)    // client 0: index, count, status, flags
#define GSP_ENTRY(n) ((volatile uint32_t*)(0x10000820u + 0x20u * (n)))
#endif  // TESTS_GUEST_GSP_TEST_H
