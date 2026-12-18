// Shared setup for programs that talk to dsp::DSP: each step sends one protocol request, as in
// t_dsp.c (3dbrew "DSP Services", https://www.3dbrew.org/wiki/DSP_Services). Header only; every
// function is static inline.
#ifndef TESTS_GUEST_DSP_TEST_H
#define TESTS_GUEST_DSP_TEST_H
#include "guest_test.h"

static inline uint32_t dsp_send(uint32_t dsp) {       // svc 0x32 SendSyncRequest; the result
  struct Regs r = {{dsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
static inline uint32_t dsp_session(void) {            // GetServiceHandle("dsp::DSP")
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707364u; cmd[2] = 0x5053443Au; cmd[3] = 8; cmd[4] = 0;
  dsp_send(c.r[1]);
  return cmd[3];
}
// A session after set-up: LoadComponent (which maps DSP memory) and a STICKY event registered
// for interrupt 2, channel 2. *event gets that event's handle.
static inline uint32_t dsp_ready(uint32_t* event) {
  static uint8_t component[0x40] __attribute__((aligned(8)));
  const uint32_t dsp = dsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001100C2u; cmd[1] = sizeof component; cmd[2] = 0xFF; cmd[3] = 0xFF;
  cmd[4] = (sizeof component << 4) | 0xA; cmd[5] = (uint32_t)component;
  dsp_send(dsp);
  struct Regs e = {{0, 1, 0, 0, 0, 0}};               // CreateEvent, STICKY
  svc_call(0x17, &e);
  cmd[0] = 0x00150082u; cmd[1] = 2; cmd[2] = 2; cmd[3] = 0; cmd[4] = e.r[1];
  dsp_send(dsp);
  *event = e.r[1];
  return dsp;
}
static inline void dsp_write_pipe(uint32_t dsp, uint32_t channel, uint16_t first) {
  static uint16_t data[2];                            // the 4-byte request data; the second
  data[0] = first;                                    // halfword is not part of the request
  data[1] = 1;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000D0082u; cmd[1] = channel; cmd[2] = 4; cmd[3] = (4u << 14) | 0x402;
  cmd[4] = (uint32_t)data;
  dsp_send(dsp);
}
static inline void dsp_set_semaphore(uint32_t dsp, uint32_t value) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00070040u; cmd[1] = value;
  dsp_send(dsp);
}
static inline void dsp_convert(uint32_t dsp, uint32_t address) {
  uint32_t* cmd = t_cmd();                            // the reply is in t_cmd()[0..2]
  cmd[0] = 0x000C0040u; cmd[1] = address;
  dsp_send(dsp);
}
#endif  // TESTS_GUEST_DSP_TEST_H
