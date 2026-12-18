// A DSP-only guest with no GSP session and no VBlank relay. Its audio frames are the only events
// it waits on: tests/guest/run.sh runs it under tests/boundary/t_audio live with a high-water mark
// of 1 and a consumer that reads nothing, so the first audio frame fills the ring and the second
// waits for the app. When the app asks the guest to stop, capture_boundary_audio must end the run
// there with exit 5. If that path ignores kStop and returns, the audio frames go on, main wakes
// for its three frames and the program ends by ExitProcess (exit 0), printing PASS; at_exit's
// publish may then print the same END line, but the run's exit code is 0 and the check requires
// exit 5 and no PASS. No VBlank relay exists that could reach publish while the program runs.
// The wait has a one-second timeout so that with no VBlank relay the scheduler has a pending wake
// time (an audio frame alone is not the only event) and does not stop by name; the event wakes
// main long before it.
#include "dsp_test.h"
#include "vblank_test.h"

void test_main(void) {
  uint32_t snd_event;
  const uint32_t dsp = dsp_ready(&snd_event);
  dsp_write_pipe(dsp, 2, 0);                          // the start-up write starts the DSP
  dsp_set_semaphore(dsp, 0x4000);                     // signals the event once
  CHECK(vb_wait_timeout(snd_event, 1000000000u, 0) == 0);
  vb_clear(snd_event);                                // ClearEvent: STICKY
  for (uint32_t k = 0; k < 3; ++k) {
    CHECK(vb_wait_timeout(snd_event, 1000000000u, 0) == 0);
    vb_clear(snd_event);
  }
  PASS("dsp_audio_stop");
}
