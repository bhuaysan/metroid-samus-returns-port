// pcm::Ops over alsa-lib (pcm.h). Built only for the device. The playback PCM is opened in
// blocking mode with S16_LE, 2 channels and the nearest rate, buffer and period the device takes;
// writes wait while the buffer is full; errors are recovered with snd_pcm_recover; pause drops
// the stream and resume prepares it again.
#include <alsa/asoundlib.h>
#include <stdio.h>

#include "pcm.h"

namespace pcm {
namespace {

struct Alsa {
  snd_pcm_t* h = nullptr;
};
Alsa g_alsa;

int fail(int r, const char* step, char* err, size_t n) {
  snprintf(err, n, "%s: %s", step, snd_strerror(r));
  return r;
}

int open(void* ctx, const char* name, const Params& want, Params* got, char* err, size_t n) {
  Alsa* a = static_cast<Alsa*>(ctx);
  int r = snd_pcm_open(&a->h, name, SND_PCM_STREAM_PLAYBACK, 0);
  if (r < 0) {
    a->h = nullptr;
    return fail(r, "snd_pcm_open", err, n);
  }
  snd_pcm_hw_params_t* hw = nullptr;
  snd_pcm_hw_params_alloca(&hw);
  unsigned rate = want.rate;
  snd_pcm_uframes_t buffer = want.buffer, period = want.period;
  int dir = 0;
  const char* step = nullptr;
  if ((r = snd_pcm_hw_params_any(a->h, hw)) < 0) step = "snd_pcm_hw_params_any";
  else if ((r = snd_pcm_hw_params_set_access(a->h, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0)
    step = "snd_pcm_hw_params_set_access (interleaved)";
  else if ((r = snd_pcm_hw_params_set_format(a->h, hw, SND_PCM_FORMAT_S16_LE)) < 0)
    step = "snd_pcm_hw_params_set_format (S16_LE)";
  else if ((r = snd_pcm_hw_params_set_channels(a->h, hw, 2)) < 0)
    step = "snd_pcm_hw_params_set_channels (2)";
  else if ((r = snd_pcm_hw_params_set_rate_near(a->h, hw, &rate, &dir)) < 0)
    step = "snd_pcm_hw_params_set_rate_near";
  else if ((r = snd_pcm_hw_params_set_buffer_size_near(a->h, hw, &buffer)) < 0)
    step = "snd_pcm_hw_params_set_buffer_size_near";
  else if ((dir = 0, r = snd_pcm_hw_params_set_period_size_near(a->h, hw, &period, &dir)) < 0)
    step = "snd_pcm_hw_params_set_period_size_near";
  else if ((r = snd_pcm_hw_params(a->h, hw)) < 0) step = "snd_pcm_hw_params";
  if (step == nullptr) {
    // The values installed (the near calls' may still move when the next one is set).
    snd_pcm_hw_params_get_rate(hw, &rate, &dir);
    snd_pcm_hw_params_get_buffer_size(hw, &buffer);
    snd_pcm_hw_params_get_period_size(hw, &period, &dir);
    snd_pcm_sw_params_t* sw = nullptr;
    snd_pcm_sw_params_alloca(&sw);
    if ((r = snd_pcm_sw_params_current(a->h, sw)) < 0) step = "snd_pcm_sw_params_current";
    else if ((r = snd_pcm_sw_params_set_start_threshold(a->h, sw, buffer)) < 0)
      step = "snd_pcm_sw_params_set_start_threshold";
    else if ((r = snd_pcm_sw_params(a->h, sw)) < 0) step = "snd_pcm_sw_params";
  }
  if (step != nullptr) {
    snd_pcm_close(a->h);
    a->h = nullptr;
    return fail(r, step, err, n);
  }
  got->rate = rate, got->buffer = buffer, got->period = period;
  return 0;
}

long write(void* ctx, const int16_t* data, unsigned long frames) {
  return long(snd_pcm_writei(static_cast<Alsa*>(ctx)->h, data, frames));
}
int recover(void* ctx, int err) { return snd_pcm_recover(static_cast<Alsa*>(ctx)->h, err, 1); }
int drop(void* ctx) { return snd_pcm_drop(static_cast<Alsa*>(ctx)->h); }
int prepare(void* ctx) { return snd_pcm_prepare(static_cast<Alsa*>(ctx)->h); }
void close(void* ctx) {
  Alsa* a = static_cast<Alsa*>(ctx);
  if (a->h != nullptr) snd_pcm_close(a->h);
  a->h = nullptr;
}
const char* text(int err) { return snd_strerror(err); }

}  // namespace

Ops alsa() { return Ops{&g_alsa, open, write, recover, drop, prepare, close, text}; }

}  // namespace pcm
