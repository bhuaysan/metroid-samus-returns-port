// Shared setup for the GX transfer tests: GX command 3 (DisplayTransfer), GX command 4
// (TextureCopy), and client 0's interrupt-queue reader. Header only; every function is static
// inline. Command words, the queue and the interrupt ids are 3dbrew "GSP Shared Memory"
// (https://www.3dbrew.org/wiki/GSP_Shared_Memory). The linear test buffer lies in this title's
// LINEAR memory at 0x30000000 (docs/titles/msr.md sections 4 and 8).
#ifndef TESTS_GUEST_TRANSFER_TEST_H
#define TESTS_GUEST_TRANSFER_TEST_H
#include "vblank_test.h"

#define DT_VRAM 0x1F000000u                           // VRAM, 0x600000 bytes (Memory layout)
#define DT_LINEAR 0x30000000u                         // 0x2000 bytes, committed by dt_setup
#define DT_DIM(w, h) ((uint32_t)(h) << 16 | (uint32_t)(w))
static uint32_t dt_gsp;

// Client 0's interrupt queue at sharedMemBase + 0 (3dbrew "GSP Shared Memory", Interrupt
// Queue): byte 0 index, byte 1 count, byte 3 flags, ids at +0xC. The relay event is signalled by
// GSP when it writes an id; the reader takes every id from the index on (index + 1 modulo 0x34,
// count - 1), then signals vb_done.
#define VB_QUEUE ((volatile uint8_t*)0x10000000u)
static uint32_t vb_relay;                             // the relay event
static uint32_t vb_done;                              // signalled by the reader, if not 0
static volatile uint32_t vb_seen[8], vb_count;        // the ids the reader took, in order
static uint64_t vb_stack[256];

static inline void vb_reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(vb_relay);
    while (VB_QUEUE[1] != 0) {
      const uint32_t i = VB_QUEUE[0];
      if (vb_count < 8) vb_seen[vb_count] = VB_QUEUE[0xC + i];
      vb_count = vb_count + 1;
      VB_QUEUE[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      VB_QUEUE[1] = (uint8_t)(VB_QUEUE[1] - 1);
    }
    if (vb_done != 0) {
      struct Regs s = {{vb_done, 0, 0, 0, 0, 0}};
      svc_call(0x18, &s);                             // SignalEvent
    }
  }
}
static inline uint32_t vb_start_reader(void) {        // CreateThread; it runs at once and waits
  struct Regs c = {{0x2F, (uint32_t)vb_reader, 0, (uint32_t)(vb_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  return c.r[0];
}

// Linear memory, then gsp::Gpu with the rendering rights (if rights), the relay event vb_relay
// registered and the shared memory mapped at 0x10000000.
static inline void dt_setup(int rights) {
  struct Regs l = {{0x10003, 0, 0, 0x2000, 3, 0}};    // ControlMemory: commit linear memory
  svc_call(0x01, &l);
  dt_gsp = gsp_session();
  if (rights) gsp_acquire(dt_gsp, 0, 0, 0xFFFF8001u);
  vb_relay = gsp_new_event();
  gsp_map(gsp_register(dt_gsp, 1, 0, vb_relay));
}
// A DisplayTransfer in GX queue entry n, with the command header's byte 3 set ("fail if busy",
// 3dbrew "GSP Shared Memory", GX Command Queue).
static inline void dt_entry(uint32_t n, uint32_t src, uint32_t dst, uint32_t in, uint32_t out,
                            uint32_t flags) {
  volatile uint32_t* e = GSP_ENTRY(n);
  e[0] = 0x01000103u;
  e[1] = src; e[2] = dst; e[3] = in; e[4] = out; e[5] = flags; e[6] = 0; e[7] = 0;
}
// One transfer in entry 0 of a fresh queue, then TriggerCmdReqQueue: for the s_ programs.
static inline void dt_one(uint32_t src, uint32_t dst, uint32_t in, uint32_t out,
                          uint32_t flags) {
  dt_entry(0, src, dst, in, out, flags);
  GSP_QUEUE[1] = 1;
  gsp_trigger(dt_gsp);
}
// A TextureCopy (GX command 4) in GX queue entry n: word 3 the size, 4 and 5 "Line width |
// (gap << 16)" in 16-byte units, 6 the flags (GSP Shared Memory), with the same header.
#define TC_DIM(width, gap) ((uint32_t)(gap) << 16 | (uint32_t)(width))
static inline void tc_entry(uint32_t n, uint32_t src, uint32_t dst, uint32_t size, uint32_t in,
                            uint32_t out, uint32_t flags) {
  volatile uint32_t* e = GSP_ENTRY(n);
  e[0] = 0x01000104u;
  e[1] = src; e[2] = dst; e[3] = size; e[4] = in; e[5] = out; e[6] = flags; e[7] = 0;
}
static inline void tc_one(uint32_t src, uint32_t dst, uint32_t size, uint32_t in, uint32_t out,
                          uint32_t flags) {
  tc_entry(0, src, dst, size, in, out, flags);
  GSP_QUEUE[1] = 1;
  gsp_trigger(dt_gsp);
}
#endif  // TESTS_GUEST_TRANSFER_TEST_H
