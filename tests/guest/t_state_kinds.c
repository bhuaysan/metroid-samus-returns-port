#include "state_test.h"

// Savestates: at the VBlank pairs of this program every guest thread is parked in a service call
// of another kind, or has just been woken by the pair. Alone it is an ordinary t_ test;
// tests/guest/state.sh also saves it at every frame (--state-save-at), loads each state in a new
// process (--state-load) and wants the saving run's lines up to the save and the loaded run's
// lines after it to be the uninterrupted run's, byte for byte.
//   V     the VBlank reader (highest priority): woken by every pair, so ready at each save
//   A     WaitSynchronizationN with a 10 s timeout, signalled by V at frame 3    (a wait)
//   B     WaitSynchronizationN with a 40 ms timeout that runs out (frame 2-3)    (a timed wait)
//   C     ArbitrateAddress on a heap page freed while it waits; V maps that page again and
//         signals it at frame 4                                        (the arbiter, freed range)
//   D     SleepThread 25 ms (frame 1-2)                                          (a sleep)
//   H     holds the APT lock twice, waits on an event V signals at frame 5
//   F     WaitSynchronizationN on the APT lock that H holds                      (a mutex)
//   main  SleepThread 70 ms (frame 4-5), then waits for V's frame 7
// Each blocked through checked_svc_<n>: r4-r11, d8-d15 and FPSCR from its own seed, checked
// after the call. A thread that never ran, or one preempted, is never parked at a pair: a ready
// thread gets the lock before the clock moves (threads.cpp, savestates).
CHECKED_SVC(0x25);   // WaitSynchronizationN
CHECKED_SVC(0x22);   // ArbitrateAddress
CHECKED_SVC(0x0A);   // SleepThread
uint32_t checked_svc_0x25(struct Regs* io, uint32_t seed);
uint32_t checked_svc_0x22(struct Regs* io, uint32_t seed);
uint32_t checked_svc_0x0A(struct Regs* io, uint32_t seed);

#define TIMEOUT 0x09401BFEu
#define ARB_WORD 0x08000000u
static uint64_t stacks[7][128];   // 1 KiB each; the tops are 8-byte aligned
static volatile uint32_t done, f_ran;
static uint32_t ea, eb, eh, edone, edummy, lock, arbiter;
static uint32_t a_list[2], b_list[1], f_list[1], h_list[1], v_list[1];

static uint32_t control_memory(uint32_t op, uint32_t addr, uint32_t size, uint32_t perm,
                                uint32_t* where) {
  struct Regs m = {{op, addr, 0, size, perm, 0}};
  svc_call(0x01, &m);
  *where = m.r[1];
  return m.r[0];
}
static uint32_t release(uint32_t m) {                 // ReleaseMutex
  struct Regs r = {{m, 0, 0, 0, 0, 0}};
  svc_call(0x14, &r);
  return r.r[0];
}

static void thread_v(uint32_t seed) {                 // the VBlank reader
  uint32_t frame = 0;
  for (;;) {
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)v_list, 1, 0, 0xFFFFFFFFu, 0}};
    const uint32_t bad = checked_svc_0x25(&w, seed + frame);
    frame += st_drain();
    st_report("V frame", frame, w.r[0], bad);
    CHECK(bad == 0 && w.r[0] == 0 && w.r[1] == 0);
    if (frame == 3) st_signal(ea);
    if (frame == 4) {
      uint32_t at = 0;
      CHECK(control_memory(3, ARB_WORD, 0x1000, 3, &at) == 0 && at == ARB_WORD);
      struct Regs g = {{arbiter, ARB_WORD, 0, 1, 0, 0}};
      svc_call(0x22, &g);                             // SIGNAL one: C
      CHECK(g.r[0] == 0);
    }
    if (frame == 5) st_signal(eh);
    if (frame == 7) st_signal(edone);
  }
}
static void thread_a(uint32_t seed) {
  struct Regs w = {{10000000000ull & 0xFFFFFFFFu, (uint32_t)a_list, 2, 0, 10000000000ull >> 32, 0}};
  const uint32_t bad = checked_svc_0x25(&w, seed);
  st_report("A wait signalled", w.r[0], w.r[1], bad);
  CHECK(bad == 0 && w.r[0] == 0 && w.r[1] == 1);
  done |= 1;
  st_exit_thread();
}
static void thread_b(uint32_t seed) {
  struct Regs w = {{40000000, (uint32_t)b_list, 1, 0, 0, 0}};
  const uint32_t bad = checked_svc_0x25(&w, seed);
  st_report("B wait timed out", w.r[0], w.r[1], bad);
  CHECK(bad == 0 && w.r[0] == TIMEOUT && w.r[1] == (uint32_t)b_list);
  done |= 2;
  st_exit_thread();
}
static void thread_c(uint32_t seed) {                 // WAIT_IF_LESS_THAN 0 < 1
  struct Regs w = {{arbiter, ARB_WORD, 1, 1, 0, 0}};
  const uint32_t bad = checked_svc_0x22(&w, seed);
  st_report("C arbiter woken", w.r[0], w.r[1], bad);
  CHECK(bad == 0 && w.r[0] == 0);
  done |= 4;
  st_exit_thread();
}
static void thread_d(uint32_t seed) {
  struct Regs w = {{25000000, 0, 0, 0, 0, 0}};
  const uint32_t bad = checked_svc_0x0A(&w, seed);
  st_report("D sleep over", w.r[0], w.r[1], bad);
  CHECK(bad == 0);
  done |= 8;
  st_exit_thread();
}
static void thread_h(uint32_t seed) {                 // holds the lock twice across the saves
  struct Regs l = {{0xFFFFFFFFu, (uint32_t)f_list, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &l);
  CHECK(l.r[0] == 0);
  l = (struct Regs){{0xFFFFFFFFu, (uint32_t)f_list, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &l);                                 // the owner's own wait: depth 2
  CHECK(l.r[0] == 0);
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)h_list, 1, 0, 0xFFFFFFFFu, 0}};
  const uint32_t bad = checked_svc_0x25(&w, seed);
  st_report("H wait signalled", w.r[0], w.r[1], bad);
  CHECK(bad == 0 && w.r[0] == 0 && w.r[1] == 0);
  CHECK(release(lock) == 0);                          // depth 1 left: F must still wait
  CHECK(f_ran == 0);
  CHECK(release(lock) == 0);                          // F takes it, and outranks H: runs now
  CHECK(f_ran == 1);
  done |= 16;
  st_exit_thread();
}
static void thread_f(uint32_t seed) {
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)f_list, 1, 0, 0xFFFFFFFFu, 0}};
  const uint32_t bad = checked_svc_0x25(&w, seed);
  f_ran = 1;
  st_report("F lock taken", w.r[0], w.r[1], bad);
  CHECK(bad == 0 && w.r[0] == 0 && w.r[1] == 0);
  CHECK(release(lock) == 0);
  done |= 32;
  st_exit_thread();
}

void test_main(void) {
  uint32_t vb_relay = 0;
  vb_setup(&vb_relay, 0, 1);                          // gsp::Gpu, the relay event, its block
  v_list[0] = vb_relay;
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u;                               // GetLockHandle: the APT lock, a mutex
  cmd[1] = 0;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0 && cmd[1] == 0);
  lock = cmd[5];
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                 // CreateAddressArbiter
  CHECK(a.r[0] == 0);
  arbiter = a.r[1];
  ea = gsp_new_event();
  eb = gsp_new_event();
  eh = gsp_new_event();
  edone = gsp_new_event();
  edummy = gsp_new_event();
  a_list[0] = edummy;
  a_list[1] = ea;
  b_list[0] = eb;
  f_list[0] = lock;
  h_list[0] = eh;
  st_create(thread_v, 0x18, 0x01000000u, stacks[6] + 128);
  st_create(thread_a, 0x20, 0x10000000u, stacks[0] + 128);
  st_create(thread_b, 0x21, 0x20000001u, stacks[1] + 128);
  uint32_t arb_at = 0, arb_freed = 0;
  CHECK(control_memory(3, ARB_WORD, 0x1000, 3, &arb_at) == 0 && arb_at == ARB_WORD);
  *(volatile uint32_t*)ARB_WORD = 0;
  st_create(thread_c, 0x22, 0x30000002u, stacks[2] + 128);
  CHECK(control_memory(1, ARB_WORD, 0x1000, 0, &arb_freed) == 0);   // freed while C waits
  st_create(thread_d, 0x23, 0x40000003u, stacks[3] + 128);
  st_create(thread_h, 0x25, 0x50000000u, stacks[4] + 128);
  st_create(thread_f, 0x24, 0x60000001u, stacks[5] + 128);
  st_report("main parks", 0, 0, 0);
  struct Regs s = {{70000000, 0, 0, 0, 0, 0}};
  uint32_t bad = checked_svc_0x0A(&s, 0x70000002u);
  st_report("main sleep over", done, 0, bad);
  CHECK(bad == 0 && done == 15);                      // A, B, C, D are through; H and F not yet
  // A 10 s timeout: a wake time is pending, so the VBlanks go on while only V runs (the
  // scheduler's no-wake stop does not end the run).
  struct Regs w = {{10000000000ull & 0xFFFFFFFFu, (uint32_t)&edone, 1, 0, 10000000000ull >> 32, 0}};
  bad = checked_svc_0x25(&w, 0x70000003u);
  st_report("main done", done, w.r[0], bad);
  CHECK(bad == 0 && w.r[0] == 0 && done == 63);
  PASS("state_kinds");
  t_exit();
}
