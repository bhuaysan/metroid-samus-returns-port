#include "guest_test.h"

// CreateThread on processor 1 (the system core) and on processor 0 (the application core).
// Both are ordinary guest threads under the one guest lock: the higher-priority one runs before
// CreateThread returns, the lower-priority one only once the main thread waits - never alongside
// it.
static volatile uint32_t ran[2];
static uint64_t stacks[2][64];

static void worker(uint32_t which) {
  ran[which] = ran[which] + 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
}
static uint32_t create(uint32_t priority, uint32_t which, uint32_t processor, uint32_t* handle) {
  const uint32_t top = (uint32_t)(stacks[which] + 64);
  struct Regs c = {{priority, (uint32_t)worker, which, top, processor, 0}};
  svc_call(0x08, &c);                                 // CreateThread
  *handle = c.r[1];
  return c.r[0];
}

void test_main(void) {
  uint32_t system = 0, app = 0;
  CHECK(create(0x18, 0, 1, &system) == 0 && system != 0);   // processor 1
  CHECK(ran[0] == 1);                                 // it ran before CreateThread returned
  CHECK(create(0x3F, 1, 0, &app) == 0 && app != 0);   // processor 0, lower priority
  for (volatile uint32_t i = 0; i < 200000; i = i + 1) {
  }
  CHECK(ran[1] == 0);                                 // no service call: it has not run
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&app, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN on its end
  CHECK(w.r[0] == 0 && ran[1] == 1 && ran[0] == 1);
  PASS("thread_processor");
}
