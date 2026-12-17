// expect-stop: no guest thread can run: every one is waiting, and the last audio frame ran only the threads it woke
#include "dsp_test.h"
// With no VBlank (there is no GSP service here) and no thread sleeping, the audio frames are all
// that is left to wake a thread. A sound thread that only waits for the next frame does not keep
// the run going while main waits for something nobody signals: the run stops by name instead of
// running until it is killed.
static uint32_t snd_event;
static uint64_t snd_stack[256];
static void snd_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    uint32_t h = snd_event;
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);                               // WaitSynchronizationN
    struct Regs c = {{snd_event, 0, 0, 0, 0, 0}};
    svc_call(0x19, &c);                               // ClearEvent
  }
}
void test_main(void) {
  const uint32_t dsp = dsp_ready(&snd_event);
  dsp_write_pipe(dsp, 2, 0);
  struct Regs t = {{0x18, (uint32_t)snd_thread, 0, (uint32_t)(snd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  struct Regs e = {{0, 1, 0, 0, 0, 0}};               // CreateEvent, STICKY: nobody signals it
  svc_call(0x17, &e);
  uint32_t h = e.r[1];
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  PASS("s_dsp_audio_only");   // reaching this line is the failure
}
