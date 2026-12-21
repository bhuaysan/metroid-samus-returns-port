// The app's audio resampler: the guest's mixed audio at the DSP's 32728 Hz
// (runtime/shared/boundary.h, kAudioRate) to the rate of the device's output stream (48000 Hz on
// the RG DS). A pure function of its state and its input, no Android header, so
// tests/app/t_resample.cpp runs the very code on the host.
//
// The filter is **linear interpolation** between the two input frames around each output frame's
// position, per channel, rounded to the nearest s16 (ties upward). No low-pass: upsampling
// 32728 -> 48000 makes no alias of its own; linear interpolation leaves images above 16364 Hz
// attenuated only by its sinc^2 response.
//
// Positions are exact integers, so the two clocks never drift apart: output frame j sits at input
// position j * in_rate / out_rate, kept as a whole part (the frames consumed) and a remainder
// `frac` in units of 1 / out_rate of an input frame. Each output frame adds in_rate to frac; every
// whole out_rate is one input frame consumed. Over any run, out_rate output frames consume
// exactly in_rate input frames (tests/app/t_resample.cpp, "rate").
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace resample {

constexpr int kChannels = 2;  // stereo, interleaved left, right (boundary.h's audio entries)

struct Linear {
  uint32_t in_rate = 0, out_rate = 0;
  uint32_t frac = 0;            // 0 .. out_rate - 1: where the next output frame sits past `left`
  uint32_t owed = 1;            // input frames to take into `left` before the next output frame
  int16_t left[kChannels] = {};  // the input frame at or before the next output frame's position
};

// False (and nothing set) unless both rates are 1 .. 1,000,000 (so in_rate + frac and the
// products below stay in range).
inline bool init(Linear* s, uint32_t in_rate, uint32_t out_rate) {
  if (in_rate == 0 || out_rate == 0 || in_rate > 1000000 || out_rate > 1000000) return false;
  *s = Linear{};
  s->in_rate = in_rate, s->out_rate = out_rate;
  return true;
}

// Writes up to `max_out` output frames into `out` from the `n_in` input frames at `in` (both
// interleaved stereo s16), and returns how many it wrote; *used is how many input frames it
// consumed. It stops when the output is full or when the next output frame needs an input frame
// past `n_in`; the state then carries over, so the next call continues exactly where this one
// stopped (calls cut anywhere give the same stream as one call).
inline size_t run(Linear* s, const int16_t* in, size_t n_in, int16_t* out, size_t max_out,
                  size_t* used) {
  size_t i = 0, o = 0;
  const int64_t den = s->out_rate;
  while (o < max_out) {
    while (s->owed > 0 && i < n_in) {
      for (int c = 0; c < kChannels; ++c) s->left[c] = in[i * kChannels + c];
      ++i, --s->owed;
    }
    if (s->owed > 0 || i >= n_in) break;  // the frame right of the position is not here yet
    const int64_t t = s->frac;
    for (int c = 0; c < kChannels; ++c) {
      const int64_t a = s->left[c], b = in[i * kChannels + c];
      // a + (b - a) * t / den, to the nearest: v / den with v in [-32768 den, 32767 den]; the
      // offset keeps the division's operand non-negative so it rounds as stated, not to zero.
      const int64_t v = a * (den - t) + b * t;
      out[o * kChannels + c] = int16_t((v + 32768 * den + den / 2) / den - 32768);
    }
    ++o;
    s->frac += s->in_rate;
    s->owed = s->frac / s->out_rate;
    s->frac %= s->out_rate;
  }
  *used = i;
  return o;
}

}  // namespace resample
