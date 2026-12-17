// expect-stop: CreateThread: all 16 thread-local blocks are in use
#include "guest_test.h"
// 16 thread-local blocks (kMaxThreads) and the main thread owns one, so the 16th CreateThread
// stops. Each created thread blocks on an event nobody signals, so none exits. t_threads_limit
// shows that the 15th still succeeds.
static uint64_t stacks[16][64];
static uint32_t event;
static void blocker(uint32_t arg) {
  (void)arg;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&event, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
}
void test_main(void) {
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  event = e.r[1];
  for (uint32_t i = 0; i < 16; ++i) {   // the 16th call is the one that stops
    struct Regs c = {{0x2F, (uint32_t)blocker, 0, (uint32_t)(stacks[i] + 64), 0xFFFFFFFEu, 0}};
    svc_call(0x08, &c);
    CHECK(c.r[0] == 0);
  }
  PASS("s_threads_limit");      // reaching this line is the failure
}
