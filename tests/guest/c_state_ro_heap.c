#include "state_test.h"

// Savestates: what a load must give back that no line of t_state_memory shows. Alone a c_
// program: tests/guest/run.sh wants exit 139 after "debug: VRAM read" (the line its c_ check
// waits for) and no PASS. tests/guest/state.sh also saves it at frames 1-3, loads each state in
// a new process and wants the same lines and the same kill:
//   heap  0x08010000, 1 page read-only (ControlMemory permission 1): the load maps it anew and
//         must leave it read-only - V writes it at frame 4, which must kill the process
//   X     waits on an event V signals at frame 2, then exits: a thread that exits after a load
//   Y     made by V at frame 3 (CreateThread joins X's host thread first), reports and exits
#define RO ((volatile uint32_t*)0x08010000u)
static uint64_t stack_v[256], stack_x[256], stack_y[256];
static uint32_t ex, edone, v_list[1], x_list[1], vb_relay;

static void thread_y(uint32_t arg) {
  st_report("Y ran", arg, RO[0], 0);
  st_exit_thread();
}
static void thread_x(uint32_t arg) {
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)x_list, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN, no timeout
  st_report("X woken", arg, w.r[0], w.r[1]);
  st_exit_thread();
}
static void thread_v(uint32_t arg) {
  uint32_t frame = 0;
  (void)arg;
  for (;;) {
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)v_list, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0);
    const uint32_t pairs = st_drain();
    if (pairs == 0) continue;
    frame += pairs;
    st_report("V frame", frame, RO[0], 0);
    if (frame == 2) st_signal(ex);
    if (frame == 3) st_create(thread_y, 0x18, 0x59, stack_y + 256);
    if (frame == 4) {
      t_print("VRAM read");
      RO[0] = 1;                                      // must kill the process
      st_report("V wrote the read-only heap", RO[0], 0, 0);
      st_signal(edone);
    }
  }
}

void test_main(void) {
  struct Regs m = {{3, 0x08010000u, 0, 0x1000, 1, 0}};
  svc_call(0x01, &m);                                 // ControlMemory commit, read-only
  CHECK(m.r[0] == 0 && m.r[1] == 0x08010000u);
  const uint32_t gsp = gsp_session();
  vb_relay = gsp_new_event();
  CHECK(gsp_map(gsp_register(gsp, 1, 0, vb_relay)) == 0);
  v_list[0] = vb_relay;
  ex = gsp_new_event();
  x_list[0] = ex;
  edone = gsp_new_event();
  st_create(thread_v, 0x18, 0, stack_v + 256);
  st_create(thread_x, 0x19, 0x58, stack_x + 256);
  st_report("main waits", RO[0], 0, 0);
  // A 10 s timeout: a wake time is pending, so the VBlanks go on (as t_state_memory).
  struct Regs w = {{10000000000ull & 0xFFFFFFFFu, (uint32_t)&edone, 1, 0, 10000000000ull >> 32, 0}};
  svc_call(0x25, &w);
  PASS("c_state_ro_heap");   // reaching this line is the failure
  t_exit();
}
