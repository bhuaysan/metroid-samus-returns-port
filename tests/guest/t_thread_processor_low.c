#include "guest_test.h"

// A thread on processor 1 (the system core) that is LOWER than the main thread (priority 0x3F,
// main is 0x30) does not run while main runs: it is under the one guest lock like every other
// thread. t_thread_processor's processor-1 thread outranks main and is handed the lock at once,
// so it cannot show a thread that skips the lock.
static volatile uint32_t ran;
static uint64_t stack_w[64];

static void worker(uint32_t arg) {
  (void)arg;
  ran = ran + 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
}

void test_main(void) {
  struct Regs c = {{0x3F, (uint32_t)worker, 0, (uint32_t)(stack_w + 64), 1, 0}};
  svc_call(0x08, &c);                                 // CreateThread, processor 1
  CHECK(c.r[0] == 0 && c.r[1] != 0);
  const uint32_t thread = c.r[1];
  for (volatile uint32_t i = 0; i < 3000000; i = i + 1) {   // main runs; no service call
    CHECK(ran == 0);
  }
  CHECK(ran == 0);                                    // the lock is main's: it has not run
  uint32_t h = thread;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN on its end
  CHECK(w.r[0] == 0 && ran == 1);                     // now it ran, once
  PASS("thread_processor_low");
}
