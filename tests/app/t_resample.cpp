// Host test of the app's resampler (app/jni/resample.h), built for the host (CMakeLists.txt,
// build/app/t_resample).
// Cases: init (refused rates), identity (equal rates give the input back), values (each output
// frame equals linear interpolation at its exact position, rounded to the nearest, computed here
// independently in long double), chunks (a stream cut into calls of random sizes equals one
// call), rate (out_rate output frames take exactly in_rate input frames, over 10 s), frequency
// (a 1000 Hz sine at 32728 Hz comes out at 1000 Hz at 48000 Hz: 2000 zero crossings a second).
// Prints "PASS resample" last, or "FAIL <case>: ..." and exits 1.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "resample.h"

namespace {

int failures = 0;

void fail(const char* what, const char* detail) {
  printf("FAIL %s: %s\n", what, detail);
  ++failures;
}

uint32_t rng = 12345;
int16_t noise() {
  rng = rng * 1103515245u + 12345u;
  return int16_t(rng >> 16);
}

constexpr uint32_t kIn = 32728, kOut = 48000;

// The expected output frame j of the stream `in` (n frames), independently of resample.h: the
// position j * in_rate / out_rate as a fraction, a + (b - a) * t, floor(x + 0.5).
int16_t expected(const int16_t* in, uint64_t j, int c, uint32_t in_rate, uint32_t out_rate) {
  const uint64_t num = j * in_rate;
  const uint64_t k = num / out_rate, r = num % out_rate;
  const long double a = in[k * 2 + c], b = in[(k + 1) * 2 + c];
  const long double x = a + (b - a) * (long double)r / (long double)out_rate;
  return int16_t(floorl(x + 0.5L));
}

void init_case() {
  resample::Linear s;
  if (resample::init(&s, 0, kOut) || resample::init(&s, kIn, 0) ||
      resample::init(&s, 1000001, kOut) || !resample::init(&s, kIn, kOut))
    fail("init", "a zero or too large rate is accepted, or 32728 -> 48000 is refused");
}

void identity_case() {
  const size_t n = 1000;
  static int16_t in[n * 2], out[n * 2];
  for (size_t i = 0; i < n * 2; ++i) in[i] = noise();
  resample::Linear s;
  resample::init(&s, 44100, 44100);
  size_t used = 0;
  const size_t got = resample::run(&s, in, n, out, n, &used);
  // Every output frame but the last input frame's (its right neighbour is not there yet); all n
  // input frames are taken, the last as the next call's left neighbour.
  if (got != n - 1 || used != n || memcmp(in, out, (n - 1) * 2 * sizeof(int16_t)) != 0) {
    char d[96];
    snprintf(d, sizeof d, "%zu frames from %zu used, or they differ from the input", got, used);
    fail("identity", d);
  }
}

constexpr size_t kN = 40000;  // input frames for values and chunks
int16_t g_in[kN * 2];
int16_t g_one[kN * 3 * 2], g_cut[kN * 3 * 2];

size_t one_call(int16_t* out) {
  resample::Linear s;
  resample::init(&s, kIn, kOut);
  size_t used = 0;
  return resample::run(&s, g_in, kN, out, kN * 3, &used);
}

void values_case() {
  for (size_t i = 0; i < kN * 2; ++i) g_in[i] = noise();
  // Full-scale steps too, where rounding and the range limits show.
  for (size_t i = 0; i < 64; ++i) g_in[i] = (i & 2) ? 32767 : -32768;
  const size_t got = one_call(g_one);
  // Frames j with floor(j * in / out) + 1 < kN: the right neighbour is within the input.
  const size_t want = size_t(((uint64_t(kN) - 1) * kOut - 1) / kIn) + 1;
  if (got != want) {
    char d[96];
    snprintf(d, sizeof d, "%zu output frames from %zu input frames, expected %zu", got, kN, want);
    fail("values", d);
    return;
  }
  for (size_t j = 0; j < got; ++j)
    for (int c = 0; c < 2; ++c)
      if (g_one[j * 2 + c] != expected(g_in, j, c, kIn, kOut)) {
        char d[128];
        snprintf(d, sizeof d, "frame %zu channel %d is %d, linear interpolation gives %d", j, c,
                 g_one[j * 2 + c], expected(g_in, j, c, kIn, kOut));
        fail("values", d);
        return;
      }
}

void chunks_case() {
  const size_t got = one_call(g_one);
  resample::Linear s;
  resample::init(&s, kIn, kOut);
  size_t in_pos = 0, out_pos = 0, in_have = 0;
  // The input arrives in pieces of 1-400 frames, the output is asked for in pieces of 1-1000
  // (the callback's numFrames varies); each call sees only the input not yet consumed.
  while (out_pos < got) {
    size_t ask = 1 + size_t(noise() + 32768) % 1000, used = 0;
    if (ask > got - out_pos) ask = got - out_pos;
    const size_t n = resample::run(&s, g_in + in_pos * 2, in_have - in_pos, g_cut + out_pos * 2,
                                   ask, &used);
    in_pos += used, out_pos += n;
    if (n < ask) {  // it stopped for want of input: more arrives
      if (in_have == kN) break;
      in_have += 1 + size_t(noise() + 32768) % 400;
      in_have = in_have > kN ? kN : in_have;
    }
  }
  if (out_pos != got || memcmp(g_one, g_cut, got * 2 * sizeof(int16_t)) != 0) {
    char d[96];
    snprintf(d, sizeof d, "%zu of %zu frames, or the cut stream differs from one call", out_pos, got);
    fail("chunks", d);
  }
}

void rate_case() {
  // 10 s: out_rate output frames at a time, fed one input frame at a time as the callback would
  // be fed; after each second's 48000 frames exactly 32728 more input frames are consumed.
  resample::Linear s;
  resample::init(&s, kIn, kOut);
  int16_t one[2] = {0, 0}, out[2];
  uint64_t consumed = 0;
  for (int second = 1; second <= 10; ++second) {
    for (uint32_t j = 0; j < kOut;) {
      size_t used = 0;
      const size_t n = resample::run(&s, one, 1, out, 1, &used);
      consumed += used, j += uint32_t(n);
    }
    // Output frame 48000 * second sits exactly on input frame 32728 * second: with the frames
    // owed (taken at the next call) that is 32728 * second + 1 frames taken as `left` in all
    // (input frame 0 included).
    if (consumed + s.owed != uint64_t(kIn) * uint64_t(second) + 1) {
      char d[96];
      snprintf(d, sizeof d, "after %d s: %llu input frames consumed or owed, expected %llu", second,
               (unsigned long long)(consumed + s.owed), (unsigned long long)(uint64_t(kIn) * second + 1));
      fail("rate", d);
      return;
    }
  }
}

void frequency_case() {
  static int16_t in[(kIn + 2) * 2], out[(kOut + 8) * 2];
  for (uint32_t i = 0; i < kIn + 2; ++i) {
    const double v = 20000.0 * cos(2.0 * M_PI * 1000.0 * double(i) / kIn);  // crossings mid-way
    in[i * 2] = in[i * 2 + 1] = int16_t(lround(v));
  }
  resample::Linear s;
  resample::init(&s, kIn, kOut);
  size_t used = 0;
  const size_t got = resample::run(&s, in, kIn + 2, out, kOut, &used);
  int crossings = 0;
  for (size_t j = 1; j < got; ++j)
    if ((out[(j - 1) * 2] < 0) != (out[j * 2] < 0)) ++crossings;
  if (got != kOut || crossings != 2000) {
    char d[96];
    snprintf(d, sizeof d, "%zu frames, %d zero crossings in one second (1000 Hz: 2000)", got, crossings);
    fail("frequency", d);
  }
}

}  // namespace

int main() {
  init_case();
  identity_case();
  values_case();
  chunks_case();
  rate_case();
  frequency_case();
  if (failures != 0) return 1;
  printf("PASS resample\n");
  return 0;
}
