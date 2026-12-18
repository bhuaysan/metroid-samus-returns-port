// Raw requests to dsp::DSP for programs that send ONE wrong word. Each function builds the
// request words as dsp_test.h and t_dsp.c do, except for the arguments it is given. Header only;
// every function is static inline.
#ifndef TESTS_GUEST_DSP_EDGE_TEST_H
#define TESTS_GUEST_DSP_EDGE_TEST_H
#include "dsp_test.h"

static inline void dsp_load_raw(uint32_t dsp, uint32_t size, uint32_t program_mask,
                                uint32_t data_mask, uint32_t desc, uint32_t addr) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001100C2u; cmd[1] = size; cmd[2] = program_mask; cmd[3] = data_mask;
  cmd[4] = desc; cmd[5] = addr;
  dsp_send(dsp);
}
static inline void dsp_register_raw(uint32_t dsp, uint32_t interrupt, uint32_t channel,
                                    uint32_t word3, uint32_t event) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00150082u; cmd[1] = interrupt; cmd[2] = channel; cmd[3] = word3; cmd[4] = event;
  dsp_send(dsp);
}
static inline uint32_t dsp_new_event(uint32_t reset_type) {   // CreateEvent; the handle
  struct Regs e = {{0, reset_type, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  return e.r[1];
}
static inline uint32_t dsp_semaphore_event(uint32_t dsp) {    // GetSemaphoreEventHandle; word 3
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00160000u;
  dsp_send(dsp);
  return cmd[3];
}
// ReadPipeIfPossible with every word as given; size is the halfword in word 3, the static
// buffer (descriptor and address) is at +0x100.
static inline void dsp_read_raw(uint32_t dsp, uint32_t channel, uint32_t peer, uint32_t size,
                                uint32_t desc, uint32_t addr) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001000C0u; cmd[1] = channel; cmd[2] = peer; cmd[3] = size;
  cmd[0x40] = desc; cmd[0x41] = addr;
  dsp_send(dsp);
}
// WaitSynchronizationN on one handle, no timeout: returns when it is signalled; otherwise
// nothing can signal it and the loader stops the process ("no guest thread can run").
static inline void dsp_wait_one(uint32_t handle) {
  uint32_t h = handle;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
}
#endif  // TESTS_GUEST_DSP_EDGE_TEST_H
