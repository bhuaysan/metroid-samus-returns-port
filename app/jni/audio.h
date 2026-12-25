// The app's audio sink: an AAudio output stream whose data callback reads the boundary's audio
// ring (runtime/shared/boundary.h, read_audio) and resamples it from 32728 Hz to the stream's rate
// (resample.h).
#pragma once

#include <stdint.h>

#include "../../runtime/shared/boundary.h"

namespace audio {

// What the sink saw (read by the render thread at any time; written by the callback).
struct Counts {
  uint32_t read = 0;        // audio frames (160 stereo samples) read from the ring
  uint32_t underruns = 0;   // callbacks that found the ring short while the guest ran (counted
                            // from the first frame read until the guest stops or is asked to)
  uint64_t silent = 0;      // output frames of silence those callbacks wrote
  uint64_t first_ns = 0, last_ns = 0;  // CLOCK_MONOTONIC of the first and the last frame read
  uint32_t callbacks = 0;
  int32_t min_frames = 0, max_frames = 0;  // numFrames of the callbacks, smallest and largest
  int32_t xruns = 0;        // AAudioStream_getXRunCount: the stream's own underruns, all streams
  uint32_t reopened = 0;    // streams reopened after an error callback (a route change)
  int32_t rate = 0;         // the rate of the stream opened last (output frames a second)
  // The time stretcher (stretch.h), at 32728 Hz; with it off src_in follows src_out. A window's ratio is
  // the difference of src_in over that of src_out, its delay that of ahead_sum over ahead_n.
  uint64_t src_in = 0;      // samples passed by (a repeat counts once)
  uint64_t src_out = 0;     // samples given to the resampler
  uint64_t ahead_sum = 0;   // samples waiting (ring and store) at each callback's start, summed
  uint32_t ahead_n = 0;     // the callbacks summed
  uint32_t jumps = 0;       // places where the sound was repeated or left out
  uint32_t holds = 0;       // times the sound ran out and the stretcher held it
  bool bad = false;         // read_audio found a broken index: the callback stopped reading
};

// Opens the stream (not yet started). False, logged, when there is none: the app then runs
// without sound and must not set audio_consumer.
bool open();
// Whether the sink stretches the sound of a slow guest (stretch.h; default on). Before start().
void set_stretch(bool on);
// Starts the stream reading `m`'s ring; `m` must stay mapped until stop().
bool start(boundary::Map* m);
// Pauses the stream (no callback reads the ring) and starts it again; a stream reopened after an
// error while paused starts only on resume(). open() begins unpaused.
void pause();
void resume();
// Stops and closes the stream; when it returns no reopen thread of this run is left, and none
// that an error callback may still start acts on a stream (audio.cpp, reopen()).
void stop();
Counts counts();
// The data callback's times so far, one counter per microsecond (cbtime::kBuckets of them, into
// `out`), and the largest since the last call of callback_max_take() (us), which resets it. Over
// every stream of the process.
void callback_times(uint32_t* out);
uint32_t callback_max_take();

}  // namespace audio
