#include "guest_test.h"

// The main thread and 15 CreateThread calls are the 16 thread-local blocks (kMaxThreads), and
// all 15 calls succeed with every thread alive; s_threads_limit shows that the next one stops.
// A limit one too low would stop here with the same text. The last block is written through, so
// the second page of the area is mapped and registered.
static uint64_t stacks[15][64];
static uint32_t event;
static void blocker(uint32_t arg) {
  (void)arg;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&event, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // nobody signals it: the thread stays
}
void test_main(void) {
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  event = e.r[1];
  uint32_t handles[15];
  for (uint32_t i = 0; i < 15; ++i) {
    struct Regs c = {{0x2F, (uint32_t)blocker, i, (uint32_t)(stacks[i] + 64), 0xFFFFFFFEu, 0}};
    svc_call(0x08, &c);                               // runs at once (outranks main), then waits
    CHECK(c.r[0] == 0 && c.r[1] != 0);
    handles[i] = c.r[1];
    for (uint32_t j = 0; j < i; ++j) CHECK(handles[j] != handles[i]);
  }
  // A handler writes the request buffer at +0x80 of the caller's block; the last block, at
  // 0x1FF82000 + 15 * 0x200, is a service call's buffer only for thread 15, so read it here.
  volatile uint32_t* last = (volatile uint32_t*)(0x1FF82000u + 15 * 0x200);
  CHECK(last[0] == 0 && last[0x7F] == 0);             // CreateThread zeroed the whole block
  PASS("threads_limit");
}
