#include "vblank_test.h"
#include "dsp_test.h"

// An audio frame that wakes no guest thread while a VBlank relay waiter exists is not the
// audio-only case: the run goes on through audio frames 1-3 and the first VBlank pair wakes the
// waiter. Audio frame k is at ceil(k * 268111856 * 20 / 4091) ticks (3dbrew "Hardware",
// https://www.3dbrew.org/wiki/Hardware, the 268,111,856 Hz tick rate; "DSP Memory Region",
// https://www.3dbrew.org/wiki/DSP_Memory_Region, 160 samples per audio frame); VBlank pair 1 is
// at ceil(268111856 / 60) = 4468531 ticks.
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  uint32_t audio_event = 0;
  const uint32_t dsp = dsp_ready(&audio_event);
  dsp_write_pipe(dsp, 2, 0);                          // starts the DSP; nobody waits on its event
  CHECK(vb_wait(relay) == 0);                         // woken by VBlank pair 1, not audio frame 1
  CHECK(vb_tick() == VB_PAIR_1 + 268ull);
  CHECK(vb_int()[0] == 0 && vb_int()[1] == 2);
  CHECK(vb_list()[0] == 2 && vb_list()[1] == 3);
  PASS("clock_audio_no_wake");
}
