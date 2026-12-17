#include "guest_test.h"

// Hand-overs among several blocked guest threads: three workers of one priority pass a token
// around a ring of ONESHOT events and back to the main thread, a sleeper wakes on the virtual
// clock between them, and two higher-priority threads wait the whole time on an event nobody
// signals until the end. Every hand-over has blocked threads that are not the next owner. The
// order is the scheduler's (3dbrew "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading: the highest-priority ready thread runs, one at a
// time). A hand-over wakes only the new owner (runtime/hle/threads.cpp hand_over); a thread
// woken that is not the owner prints "guest: hand-over: ..." there, which tests/guest/run.sh
// refuses in every guest test log.
#define ROUNDS 20
#define WORKERS 3
#define SLEEPS 4

struct Shared {
  uint32_t ev[WORKERS + 1];   // the workers' events, then the main thread's
  uint32_t idle;              // the idle threads' event
  volatile uint32_t log[ROUNDS * WORKERS + SLEEPS + 8];
  volatile uint32_t n;
  volatile uint32_t idle_woken;
};
static struct Shared sh;
static uint64_t stacks[WORKERS + 3][256];   // 2 KiB each: workers, sleeper, two idle threads

static uint32_t signal_event(uint32_t event) {        // svc 0x18 SignalEvent
  struct Regs s = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);
  return s.r[0];
}
static uint32_t wait_one(uint32_t handle) {           // svc 0x25 WaitSynchronizationN, one, no timeout
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&handle, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
static void exit_thread(void) {                       // svc 0x09 ExitThread
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);
  for (;;) {
  }
}
static uint32_t create(uint32_t priority, void (*entry)(uint32_t), uint32_t arg, uint64_t* stack_top,
                       uint32_t* handle) {
  struct Regs c = {{priority, (uint32_t)entry, arg, (uint32_t)stack_top, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, processor -2
  *handle = c.r[1];
  return c.r[0];
}
static uint32_t new_event(void) {                     // svc 0x17 CreateEvent, ONESHOT
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  return e.r[0] == 0 ? e.r[1] : 0;
}

static void worker(uint32_t id) {                     // priority 0x31: below the main thread
  for (uint32_t r = 0; r < ROUNDS; ++r) {
    if (wait_one(sh.ev[id]) != 0) break;
    sh.log[sh.n++] = 1 + id;
    signal_event(sh.ev[id + 1]);                      // the next worker, or the main thread
  }
  exit_thread();
}

static void sleeper(uint32_t arg) {                   // priority 0x31, after the workers
  (void)arg;
  for (uint32_t i = 0; i < SLEEPS; ++i) {
    struct Regs z = {{100000, 0, 0, 0, 0, 0}};        // SleepThread 100 us on the virtual clock
    svc_call(0x0A, &z);
    sh.log[sh.n++] = 9;
  }
  exit_thread();
}

static void idle(uint32_t arg) {                      // priority 0x20: above everyone
  wait_one(sh.idle);                                  // blocked until the end
  sh.idle_woken += arg;
  exit_thread();
}

void test_main(void) {
  for (uint32_t i = 0; i <= WORKERS; ++i) CHECK((sh.ev[i] = new_event()) != 0);
  CHECK((sh.idle = new_event()) != 0);
  uint32_t h[WORKERS + 3];
  for (uint32_t i = 0; i < 2; ++i)                    // they run at once and block
    CHECK(create(0x20, idle, 1u << (4 * i), stacks[WORKERS + 1 + i] + 256, &h[WORKERS + 1 + i]) == 0);
  for (uint32_t i = 0; i < WORKERS; ++i) CHECK(create(0x31, worker, i, stacks[i] + 256, &h[i]) == 0);
  CHECK(create(0x31, sleeper, 0, stacks[WORKERS] + 256, &h[WORKERS]) == 0);
  CHECK(sh.n == 0);                                   // lower priority: none has run yet

  for (uint32_t r = 0; r < ROUNDS; ++r) {
    const uint32_t from = sh.n;
    CHECK(signal_event(sh.ev[0]) == 0);
    CHECK(sh.n == from);                              // the worker is below main: not yet
    CHECK(wait_one(sh.ev[WORKERS]) == 0);             // main blocks; the ring runs, then main
    uint32_t seen = 0;                                // the workers in ring order, sleeps between
    for (uint32_t k = from; k < sh.n; ++k) {
      if (sh.log[k] == 9) continue;
      CHECK(sh.log[k] == 1 + seen);
      ++seen;
    }
    CHECK(seen == WORKERS);
  }
  struct Regs z = {{1000000, 0, 0, 0, 0, 0}};         // SleepThread 1 ms: the sleeper ends
  svc_call(0x0A, &z);
  uint32_t sleeps = 0;
  for (uint32_t k = 0; k < sh.n; ++k) sleeps += sh.log[k] == 9;
  CHECK(sleeps == SLEEPS);
  CHECK(sh.n == ROUNDS * WORKERS + SLEEPS);
  CHECK(sh.idle_woken == 0);

  CHECK(signal_event(sh.idle) == 0);                  // ONESHOT: one idle thread, first come
  CHECK(sh.idle_woken == 1);                          // above main: it ran before the return
  CHECK(signal_event(sh.idle) == 0);
  CHECK(sh.idle_woken == 0x11);
  for (uint32_t i = 0; i < WORKERS + 3; ++i) CHECK(wait_one(h[i]) == 0);   // every one ended
  PASS("threads_handover");
}
