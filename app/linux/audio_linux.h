// msr-linux's audio sink: audio.h over an ALSA playback PCM (pcm.h), in audio_alsa.cpp. What
// Linux adds to audio.h: the output device, chosen before the run.
#ifndef APP_LINUX_AUDIO_LINUX_H
#define APP_LINUX_AUDIO_LINUX_H

#include "pcm.h"

namespace audio {

// The device the next open() opens: `ops` (pcm::alsa() on the device, a fake in the tests), the
// PCM's name (alsa-lib's, e.g. "default") and the buffer to ask for, in frames at kRate (0:
// kBuffer). Called before open(); `name` stays valid for the run. Without it open() refuses, by name.
void configure(const pcm::Ops& ops, const char* name, unsigned long buffer = 0);

// The period and buffer the sink asks the device for, in frames at kRate (pcm.h's Params).
// ASSUMPTION: a 10 ms period and a 40 ms buffer, with the ring's high-water mark at 16 audio
// frames, carry the sound over the guest's stalls; flips if a run counts noticeable underrun
// silence or the sound lags the picture too far.
constexpr unsigned kRate = 48000;
constexpr unsigned long kPeriod = 480, kBuffer = 1920;

}  // namespace audio

#endif  // APP_LINUX_AUDIO_LINUX_H
