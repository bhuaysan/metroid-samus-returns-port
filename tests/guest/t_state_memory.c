#include "state_test.h"

// Savestates: the memory a state stores and what a load maps again. Alone an ordinary t_ test;
// tests/guest/state.sh saves it at every frame, loads each state in a new process and compares
// the split runs' lines with the uninterrupted run's, byte for byte (with --gx-hash 1: the
// frame's GX fingerprint line comes from the frame's input step, which the loaded run takes
// itself).
//   heap    0x08000000, 4 pages read-write: page 1 stays zero (a page the state leaves out)
//   heap    0x08010000, 1 page read-only (ControlMemory permission 1): zero; freed at frame 3
//   linear  0x3000 at the linear heap's start; at frame 3 two more pages, which must land where
//           the uninterrupted run puts it (the linear heap's end is in the state)
// V, the VBlank reader, changes the heap at every pair, sums the pages, hands GSP a command list
// (its fingerprint changes with the frame) and at frame 3 makes an event, whose handle value
// must be the uninterrupted run's (the handle counter is in the state).
CHECKED_SVC(0x25);   // WaitSynchronizationN
uint32_t checked_svc_0x25(struct Regs* io, uint32_t seed);

#define HEAP ((volatile uint32_t*)0x08000000u)
#define RO ((volatile uint32_t*)0x08010000u)
static uint64_t stack_v[256];
// A page of the image's own data that starts as 7 and is all zero from the start on: a state
// leaves it out, so a load must clear what the new process's image has there.
static volatile uint32_t lone[1024] __attribute__((aligned(4096))) = {7};
static uint32_t gsp, limit, edone, linear, ro_mapped = 1, v_list[1], vb_relay;

static uint32_t commit(uint32_t op, uint32_t addr, uint32_t size, uint32_t perm, uint32_t* where) {
  struct Regs m = {{op, addr, 0, size, perm, 0}};
  svc_call(0x01, &m);                                 // ControlMemory
  *where = m.r[1];
  return m.r[0];
}
static uint32_t committed(void) {                     // GetResourceLimitCurrentValues(name 1)
  uint32_t name = 1, out[2] = {0, 0};
  struct Regs r = {{(uint32_t)out, limit, (uint32_t)&name, 1, 0, 0}};
  svc_call(0x3A, &r);
  CHECK(r.r[0] == 0);
  return out[0];
}
static uint32_t sum(void) {
  uint32_t s = 0;
  for (uint32_t i = 0; i < 0x1000; ++i) s = s * 31u + HEAP[i];   // the four heap pages
  for (uint32_t i = 0; ro_mapped && i < 0x400; ++i) s = s * 31u + RO[i];
  for (uint32_t i = 0; i < 0xC00; ++i) s = s * 31u + ((volatile uint32_t*)linear)[i];
  return s + lone[0];
}
static void command_list(uint32_t frame) {            // ProcessCommandList, one per frame
  volatile uint32_t* list = (volatile uint32_t*)(linear + 0x2000);
  for (uint32_t i = 0; i < 8; ++i) list[i] = frame * 0x01010101u + i;
  volatile uint8_t* queue = (volatile uint8_t*)0x10000800u;
  volatile uint32_t* entry = (volatile uint32_t*)(0x10000820u + 0x20u * queue[0]);
  entry[0] = 1;
  entry[1] = linear + 0x2000;
  entry[2] = 32;
  entry[3] = entry[4] = entry[5] = entry[6] = entry[7] = 0;
  queue[1] = 1;
  CHECK(gsp_trigger(gsp) == 0);
}

static void thread_v(uint32_t seed) {
  uint32_t frame = 0;
  for (;;) {
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)v_list, 1, 0, 0xFFFFFFFFu, 0}};
    const uint32_t bad = checked_svc_0x25(&w, seed + frame);
    CHECK(bad == 0 && w.r[0] == 0);
    const uint32_t pairs = st_drain();
    if (pairs == 0) continue;                         // the command list's P3D
    frame += pairs;
    HEAP[frame] = 0xA5000000u + frame;                // page 0
    HEAP[0xBFF] += frame;                             // page 2's last word
    ((volatile uint32_t*)linear)[frame] = frame << 8;
    st_report("V frame", frame, sum(), committed());
    command_list(frame);
    if (frame == 3) {
      uint32_t l2 = 0, freed = 0;
      CHECK(commit(0x10003, 0, 0x2000, 3, &l2) == 0);  // the linear heap's next two pages
      *(volatile uint32_t*)l2 = 0x5EED0000u;
      CHECK(commit(1, 0x08010000u, 0x1000, 0, &freed) == 0);   // free the read-only page
      ro_mapped = 0;
      const uint32_t e = gsp_new_event();
      st_report("V frame 3 made", l2, e, committed());
    }
    if (frame == 5) st_signal(edone);
  }
}

void test_main(void) {
  struct Regs lim = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x38, &lim);                               // GetResourceLimit
  CHECK(lim.r[0] == 0);
  limit = lim.r[1];
  lone[0] = 0;
  uint32_t at = 0;
  CHECK(commit(3, 0x08000000u, 0x4000, 3, &at) == 0 && at == 0x08000000u);
  CHECK(commit(3, 0x08010000u, 0x1000, 1, &at) == 0 && at == 0x08010000u);
  CHECK(commit(0x10003, 0, 0x3000, 3, &linear) == 0);
  for (uint32_t i = 0; i < 16; ++i) HEAP[i] = 0x11110000u + i;   // page 0
  HEAP[0xBFF] = 0x22220000u;                          // page 2's last word; page 1 stays zero
  HEAP[0xC00] = 0x33330000u;                          // page 3's first word
  ((volatile uint32_t*)linear)[0] = 0x44440000u;
  gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);                // the rights, for the command lists
  vb_relay = gsp_new_event();
  CHECK(gsp_map(gsp_register(gsp, 1, 0, vb_relay)) == 0);
  v_list[0] = vb_relay;
  edone = gsp_new_event();
  st_create(thread_v, 0x18, 0x02000000u, stack_v + 256);
  st_report("main waits", linear, sum(), committed());
  // A 10 s timeout: a wake time is pending, so the VBlanks go on while only V runs (the
  // scheduler's no-wake stop does not end the run).
  struct Regs w = {{10000000000ull & 0xFFFFFFFFu, (uint32_t)&edone, 1, 0, 10000000000ull >> 32, 0}};
  const uint32_t bad = checked_svc_0x25(&w, 0x70000004u);
  st_report("main done", w.r[0], sum(), bad);
  CHECK(bad == 0 && w.r[0] == 0 && HEAP[0x400] == 0 && HEAP[5] == 0xA5000005u);
  PASS("state_memory");
  t_exit();
}
