#include "state_test.h"
#include "transfer_test.h"

// Savestates: a save refused for a reason the scheduler returns as a string names that reason.
// The main thread exits while the VBlank reader still runs, so --state-save-at 1 at the first
// pair refuses with "the main thread has exited" (not an empty reason), then the reader ends
// the program as usual.
static uint64_t stack[256];

static void thread_reader(uint32_t arg) {
  (void)arg;
  uint32_t frame = 0;
  while (frame < 2) {
    uint32_t h = vb_relay;
    struct Regs w = {{10000000000ull & 0xFFFFFFFFu, (uint32_t)&h, 1, 0, 10000000000ull >> 32, 0}};
    svc_call(0x25, &w);                               // a timed wait keeps the clock moving
    CHECK(w.r[0] == 0);
    while (VB_QUEUE[1] != 0) {
      const uint32_t i = VB_QUEUE[0];
      frame += VB_QUEUE[0xC + i] == 2;
      VB_QUEUE[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      VB_QUEUE[1] = (uint8_t)(VB_QUEUE[1] - 1);
    }
  }
  PASS("state_refused");
  t_exit();
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  st_create(thread_reader, 0x2F, 0, stack + 256);
  st_exit_thread();                                   // the main thread has exited
  for (;;) {
  }
}
