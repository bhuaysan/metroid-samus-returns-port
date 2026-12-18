// Shared helpers for the VBlank pair tests. The relay event and the shared memory block are
// gsp::Gpu's (gsp_test.h); the block is mapped in the shared-block area at 0x10000000 (3dbrew
// "Memory layout", https://www.3dbrew.org/wiki/Memory_layout, Shared memory), as gsp_test.h
// does. The interrupt queue is at sharedMemBase + 0: byte 0 index, byte 1
// count, byte 2 missed others, byte 3 flags (bit 0 skip PDC), words 4 and 8 missed PDC0/PDC1, and
// the list of ids at +0xC, 0x34 entries (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory). Header only; every function is static inline.
#ifndef TESTS_GUEST_VBLANK_TEST_H
#define TESTS_GUEST_VBLANK_TEST_H
#include "gsp_test.h"

static inline volatile uint8_t* vb_int(void) { return (volatile uint8_t*)0x10000000u; }
static inline volatile uint8_t* vb_list(void) { return (volatile uint8_t*)0x10000000u + 0xC; }

static inline uint64_t vb_tick(void) {               // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static inline uint32_t vb_wait(uint32_t event) {     // WaitSynchronizationN, one, no timeout
  uint32_t h = event;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
static inline uint32_t vb_wait_timeout(uint32_t event, uint32_t ns_lo, uint32_t ns_hi) {
  uint32_t h = event;
  struct Regs w = {{ns_lo, (uint32_t)&h, 1, 0, ns_hi, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
static inline void vb_clear(uint32_t event) {        // svc 0x19 ClearEvent
  struct Regs c = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);
}
static inline void vb_sleep(uint32_t ns_lo, uint32_t ns_hi) {   // svc 0x0A SleepThread
  struct Regs s = {{ns_lo, ns_hi, 0, 0, 0, 0}};
  svc_call(0x0A, &s);
}
static inline uint32_t vb_new_event(uint32_t reset_type) {     // CreateEvent
  struct Regs e = {{0, reset_type, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  return e.r[1];
}
// A gsp::Gpu session with the relay queue registered for *relay and, unless map is 0, its shared
// block mapped at 0x10000000. *relay is a ONESHOT event made here.
static inline uint32_t vb_setup(uint32_t* relay, int rights, int map) {
  const uint32_t gsp = gsp_session();
  if (rights) gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  *relay = gsp_new_event();
  const uint32_t block = gsp_register(gsp, 1, 0, *relay);
  if (map) CHECK(gsp_map(block) == 0);
  return gsp;
}
static inline void vb_exit_thread(void) {            // svc 0x09 ExitThread
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);
  for (;;) {
  }
}
// The nanoseconds whose SleepThread or wait timeout rounds up to exactly `ticks` ticks, for
// ticks below 268,111,856 (runtime/hle/threads.cpp ticks_from_ns: ceil(ns * 268111856 / 1e9)).
// A binary search because guest C has no division runtime.
static inline uint32_t vb_ns_for_ticks(uint64_t ticks) {
  const uint64_t T = 268111856ull, B = 1000000000ull;
  const uint64_t target = (ticks - 1ull) * B + 1ull;
  uint64_t lo = 0, hi = B;
  while (lo < hi) {
    const uint64_t mid = (lo + hi) >> 1;
    if (mid * T >= target) hi = mid;
    else lo = mid + 1;
  }
  return (uint32_t)lo;
}
// VBlank pair k on the virtual clock: ceil(k * 268111856 / 60) ticks (the ARM11 tick rate,
// 3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware).
#define VB_PAIR_1 4468531ull
#define VB_PAIR_2 8937062ull
#define VB_PAIR_3 13405593ull
#define VB_PAIR_4 17874124ull
#define VB_PAIR_5 22342655ull
#endif  // TESTS_GUEST_VBLANK_TEST_H
