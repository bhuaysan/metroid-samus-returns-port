// msr-linux's sound output device: what the audio sink (audio_alsa.cpp) needs of an ALSA
// playback PCM, as a table of functions - on the device alsa_ops.cpp over alsa-lib, in the host
// tests a fake (tests/app/t_linux_audio.cpp) - so that the sink's reading, pacing, fades,
// underruns, pause and every refusal run on the host.
#ifndef APP_LINUX_PCM_H
#define APP_LINUX_PCM_H

#include <stddef.h>
#include <stdint.h>

namespace pcm {

// A playback stream's shape: frames a second, frames a period (one write the sink makes), frames
// of the device's buffer. Always interleaved signed 16-bit little-endian, 2 channels.
struct Params {
  unsigned rate = 0;
  unsigned long period = 0, buffer = 0;
};

struct Ops {
  void* ctx;
  // Opens the PCM `name` for playback in blocking mode with S16_LE, 2 channels and the values
  // nearest to `want` the device takes, written to `got`; the stream starts by itself once its
  // buffer is full. 0, or a negative errno with `err` naming the step that failed.
  int (*open)(void* ctx, const char* name, const Params& want, Params* got, char* err,
              size_t err_size);
  // Writes `frames` frames, waiting while the device's buffer is full (snd_pcm_writei): the frames
  // written (fewer only when interrupted), or a negative errno (-EPIPE: an underrun of the device,
  // -ESTRPIPE: suspended).
  long (*write)(void* ctx, const int16_t* data, unsigned long frames);
  // After a write's error: makes the stream writable again (snd_pcm_recover): 0, or a negative
  // errno when it cannot.
  int (*recover)(void* ctx, int err);
  // Stops the stream and discards what is buffered (snd_pcm_drop), and prepares it to start again
  // with the next writes (snd_pcm_prepare). 0 or a negative errno.
  int (*drop)(void* ctx);
  int (*prepare)(void* ctx);
  void (*close)(void* ctx);
  const char* (*text)(int err);  // snd_strerror
};

// The device's ALSA (alsa_ops.cpp; not in the host tests).
Ops alsa();

}  // namespace pcm

#endif  // APP_LINUX_PCM_H
