// Shared setup for the MemoryFill tests: GX command 2 on the GSP transfer setup. Header only;
// every function is static inline. Command words: 3dbrew "GSP Shared Memory"
// (https://www.3dbrew.org/wiki/GSP_Shared_Memory, MemoryFill): words 1-3 buffer 0
// start/value/end, words 4-6 buffer 1 start/value/end, word 7 control0 | (control1 << 16).
// Control bit 0 starts the fill and bits 8-9 are the fill width, 2 = 32-bit (3dbrew "GPU/External
// Registers", https://www.3dbrew.org/wiki/GPU/External_Registers, Memory Fill).
#ifndef TESTS_GUEST_MEMFILL_TEST_H
#define TESTS_GUEST_MEMFILL_TEST_H
#include "transfer_test.h"

#define MF_CONTROL 0x0201u   // start bit 0, 32-bit fill width 2

// A MemoryFill in GX queue entry n, with the command header's byte 3 set ("fail if busy",
// 3dbrew "GSP Shared Memory", GX Command Queue).
static inline void mf_entry(uint32_t n, uint32_t s0, uint32_t v0, uint32_t e0,
                            uint32_t s1, uint32_t v1, uint32_t e1,
                            uint32_t c0, uint32_t c1) {
  volatile uint32_t* e = GSP_ENTRY(n);
  e[0] = 0x01000102u;
  e[1] = s0; e[2] = v0; e[3] = e0;
  e[4] = s1; e[5] = v1; e[6] = e1;
  e[7] = c0 | (c1 << 16);
}
// One MemoryFill with only buffer 0 in entry 0 of a fresh queue, then TriggerCmdReqQueue: for
// the s_ programs.
static inline void mf_one(uint32_t s0, uint32_t v0, uint32_t e0, uint32_t c0) {
  mf_entry(0, s0, v0, e0, 0, 0, 0, c0, 0);
  GSP_QUEUE[1] = 1;
  gsp_trigger(dt_gsp);
}
#endif  // TESTS_GUEST_MEMFILL_TEST_H
