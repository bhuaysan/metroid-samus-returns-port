// expect-stop: no guest thread can run: every one is waiting or has ended
#include "dsp_test.h"
// A started DSP whose audio frame wakes no thread, with no thread sleeping and no VBlank (there
// is no GSP service here): nothing can wake a thread, and the run stops at the first audio
// frame, as it stopped before audio frames had a clock.
void test_main(void) {
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  struct Regs e = {{0, 1, 0, 0, 0, 0}};               // CreateEvent, STICKY: nobody signals it
  svc_call(0x17, &e);
  uint32_t h = e.r[1];
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  PASS("s_dsp_audio_none");   // reaching this line is the failure
}
