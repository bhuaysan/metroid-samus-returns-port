// expect-stop: no guest thread can run: every one is waiting, and the last VBlank ran only the threads it woke
#include "vblank_test.h"
#include "dsp_test.h"

// Between VBlank pair 1 and pair 2 one audio frame wakes a second thread. The VBlank-woken set is
// kept across that frame's wake and the audio-woken thread taking the lock, so pair 2 stops at
// "the last VBlank ran only the threads it woke" instead of waking the VBlank waiter again.
static uint32_t relay, audio_event, dsp;
static volatile uint32_t started;
static uint64_t stack_v[256], stack_a[256];

static void v_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    if (started) {
      t_print("FAIL gsp_vblank_audio_woken: a second VBlank woke V");
      t_exit();
    }
    started = 1;
    dsp_write_pipe(dsp, 2, 0);                        // starts the DSP between pair 1 and 2
  }
}
static void a_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    uint32_t event = audio_event;
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&event, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0);
    vb_clear(audio_event);
  }
}

void test_main(void) {
  vb_setup(&relay, 1, 1);
  dsp = dsp_ready(&audio_event);
  const uint32_t quiet = vb_new_event(0);
  struct Regs cv = {{0x20, (uint32_t)v_thread, 0, (uint32_t)(stack_v + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &cv);
  CHECK(cv.r[0] == 0);
  struct Regs ca = {{0x21, (uint32_t)a_thread, 0, (uint32_t)(stack_a + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &ca);
  CHECK(ca.r[0] == 0);
  for (uint32_t i = 0; i < 25000; ++i) vb_tick();    // ~6.70m ticks: pair 1 overdue
  CHECK(vb_wait(quiet) == 0);
  PASS("s_gsp_vblank_audio_woken");   // reaching this line is the failure
}
