#include "dsp_test.h"
// A second SetSemaphore 0x4000 signals nothing (ipc_dsp.cpp, SetSemaphore). Since audio frames
// run on the virtual clock, the started DSP's first audio frame, at 1310740 ticks, ends the wait
// below: had the second SetSemaphore signalled, the wait would end at once, long before that.
static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
void test_main(void) {
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_set_semaphore(dsp, 0x4000);                     // signals the pipe event
  struct Regs c = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);                                 // ClearEvent
  dsp_set_semaphore(dsp, 0x4000);
  CHECK(tick() < 1310740u);
  uint32_t h = event;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  CHECK(w.r[0] == 0 && w.r[1] == 0);
  CHECK(tick() == 1310740u + 268u);                   // woken by audio frame 1, not before
  PASS("dsp_semaphore_second");
}
