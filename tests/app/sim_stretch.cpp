// A host simulation of the app's sound, not a test: the real sink (app/jni/audio.cpp) on the AAudio
// stand-in, fed through a real boundary ring by a model of the guest, in virtual time.
//
//   sim_stretch <run.log> <sound.wav> <scratch.bin> <mode> [<from s> <seconds> <src s> [<out.wav>]]
//
// run.log: an app log with WINDOW lines (guest frames, audio read and guest VBlanks of each second
// and the longest interval). sound.wav: a guest's --audio-out. mode: ideal (a guest that never
// lags), before (stretcher off), after. from/seconds: the log's seconds to model; src: where in the
// sound to start. With <out.wav> the output is written and the run ends when the sound of
// <seconds> at full speed has been played; without it the whole stretch of the log is run.
//
// The model: in a second below 58 VBlanks a second the guest's frames take the second's time
// between them (one takes the longest interval, the others vary by a quarter) and each brings its
// share of the second's audio frames; in a faster second the guest is faster than the sound and
// the ring's high-water mark holds it. A frame's audio is written when the frame ends, and the
// next begins when all of it is in the ring. The callback comes every 960 frames of 48000 Hz.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <vector>

#include "audio.h"
#include "cbtime.h"
#include "fake.h"

namespace {

struct Second {
  int frames, read;
  double longest_ms, vblanks;
};

std::vector<Second> load_log(const char* path) {
  std::vector<Second> out;
  FILE* f = fopen(path, "r");
  if (f == nullptr) exit(2);
  static char line[1 << 14];
  while (fgets(line, sizeof line, f) != nullptr) {
    const char* p = strstr(line, "WINDOW ");
    if (p == nullptr) continue;
    unsigned a, b, read;
    const char* g = strstr(p, "guest frames ");
    const char* r = strstr(p, "audio read ");
    const char* l = strstr(p, "longest interval ");
    const char* v = strstr(p, "guest VBlanks ");
    Second s;
    if (g && r && l && v && sscanf(g, "guest frames %u-%u", &a, &b) == 2 &&
        sscanf(r, "audio read %u", &read) == 1 &&
        sscanf(l, "longest interval %lf", &s.longest_ms) == 1 &&
        sscanf(v, "guest VBlanks %lf", &s.vblanks) == 1 && b > a && read > 0) {
      s.frames = int(b - a), s.read = int(read);
      out.push_back(s);
    }
  }
  fclose(f);
  return out;
}

std::vector<int16_t> load_wav(const char* path) {
  FILE* f = fopen(path, "rb");
  if (f == nullptr) exit(2);
  std::vector<int16_t> x;
  fseek(f, 44, SEEK_SET);
  int16_t buf[4096];
  size_t n;
  while ((n = fread(buf, 2, 4096, f)) > 0) x.insert(x.end(), buf, buf + n);
  fclose(f);
  return x;
}

void save_wav(const char* path, const std::vector<int16_t>& x) {
  FILE* f = fopen(path, "wb");
  if (f == nullptr) exit(2);
  const uint32_t bytes = uint32_t(x.size() * 2), rate = 48000, byte_rate = rate * 4;
  const uint32_t riff = 36 + bytes, sixteen = 16;
  const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
  fwrite("RIFF", 1, 4, f), fwrite(&riff, 4, 1, f), fwrite("WAVEfmt ", 1, 8, f);
  fwrite(&sixteen, 4, 1, f), fwrite(&pcm, 2, 1, f), fwrite(&ch, 2, 1, f), fwrite(&rate, 4, 1, f);
  fwrite(&byte_rate, 4, 1, f), fwrite(&align, 2, 1, f), fwrite(&bits, 2, 1, f);
  fwrite("data", 1, 4, f), fwrite(&bytes, 4, 1, f);
  fwrite(x.data(), 2, x.size(), f);
  fclose(f);
}

uint32_t g_rand = 12345;
double unit() {
  g_rand = g_rand * 1103515245u + 12345u;
  return double((g_rand >> 8) & 0xffff) / 65535.0;
}

int max_step(const std::vector<int16_t>& x) {
  int m = 0;
  for (size_t i = 2; i < x.size(); ++i) m = std::max(m, abs(x[i] - x[i - 2]));
  return m;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) return 2;
  const std::vector<Second> log = load_log(argv[1]);
  const std::vector<int16_t> src = load_wav(argv[2]);
  const bool ideal = strcmp(argv[4], "ideal") == 0, after = strcmp(argv[4], "after") == 0;
  const size_t from = argc > 5 ? size_t(atoi(argv[5])) : 0;
  const size_t seconds = argc > 6 ? size_t(atoi(argv[6])) : log.size() - from;
  const double src_from = argc > 7 ? atof(argv[7]) : 0;
  const char* out_path = argc > 8 ? argv[8] : nullptr;
  const size_t src_frames = src.size() / 2 / boundary::kAudioFrameSamples;
  size_t src_at = size_t(src_from * boundary::kAudioRate) / boundary::kAudioFrameSamples;
  const size_t src_end = src_at + size_t(seconds) * boundary::kAudioRate / boundary::kAudioFrameSamples;

  boundary::Map m;
  const char* why = "";
  if (!boundary::create(argv[3], 100, &m, &why, true, 8)) return 2;
  audio::set_stretch(after);
  if (!audio::open() || !audio::start(&m)) return 2;
  boundary::store(m.control->run_state, boundary::kRunning);
  AAudioStream* s = fake::stream_last();

  boundary::AudioWriter w;
  size_t sec = from;       // the log's second being run
  int frame = 0;           // the guest frame within it
  double guest_at = 0;     // when the frame being computed ends, or ended
  double owed = 0;         // audio frames of this second not yet given to a guest frame
  int pending = 0;         // the ended frame's audio frames not yet in the ring
  double frame_s = 0.01;
  std::vector<int16_t> out;
  static int16_t buf[960 * 2];
  struct Class {
    double lo, hi;
    int seconds = 0;
    uint64_t under = 0, silent = 0;
  } cls[5] = {{0, 45}, {45, 50}, {50, 54}, {54, 58}, {58, 999}};
  audio::Counts last = audio::counts(), sec_from = last;
  size_t sec_counted = from;
  std::vector<double> ratios, delays;
  audio::Counts wall_from = last;
  int callbacks = 0, silences = 0;
  bool quiet_before = false, sound_seen = false;
  double t = 0;
  while (sec < from + seconds && sec < log.size()) {
    // The callback at t; the guest runs up to it.
    for (;;) {
      if (pending > 0) {
        if (out_path != nullptr && src_at >= src_end) break;
        const uint32_t unread =
            boundary::load(m.control->audio_written) - boundary::load(m.control->audio_read);
        if (unread >= 8) break;  // back-pressure
        boundary::write_audio(m, w, &src[(src_at++ % src_frames) * 2 * boundary::kAudioFrameSamples]);
        if (--pending == 0) {
          const Second& x = log[sec];
          if (ideal || x.vblanks >= 58) {
            frame_s = 0.012;
          } else {
            const double base = (1000.0 - x.longest_ms) / std::max(1, x.frames - 1);
            frame_s = (frame == x.frames / 2 ? x.longest_ms : base * (0.75 + 0.5 * unit())) / 1000.0;
          }
          guest_at = std::max(guest_at, t - 0.02) + frame_s;
        }
        continue;
      }
      if (guest_at > t || sec >= log.size() || sec >= from + seconds) break;
      const Second& x = log[sec];
      owed += ideal || x.vblanks >= 58 ? 204.55 / x.frames : double(x.read) / x.frames;
      pending = int(owed);
      owed -= pending;
      if (++frame >= x.frames) {
        frame = 0, ++sec;
        if (sec >= from + seconds || sec >= log.size()) break;
      }
      if (pending == 0) guest_at += frame_s;
    }
    fake::pull(s, buf, 960);
    ++callbacks;
    out.insert(out.end(), buf, buf + 960 * 2);
    bool quiet = true;
    for (int i = 0; i < 960 * 2; ++i) quiet = quiet && buf[i] == 0;
    const audio::Counts c = audio::counts();
    if (c.silent != last.silent && sound_seen && !quiet_before) ++silences;
    quiet_before = c.silent - last.silent >= 960;
    sound_seen = sound_seen || !quiet;
    last = c;
    if (callbacks % 50 == 0) {  // a wall second
      const double dout = double(c.src_out - wall_from.src_out);
      if (after && dout > 0) ratios.push_back(double(int64_t(c.src_in - wall_from.src_in)) / dout);
      const double n = double(c.ahead_n - wall_from.ahead_n);
      if (n > 0) delays.push_back(double(c.ahead_sum - wall_from.ahead_sum) / n / 32.728);
      wall_from = c;
    }
    if (sec != sec_counted && sec_counted < log.size()) {
      for (Class& k : cls)
        if (log[sec_counted].vblanks >= k.lo && log[sec_counted].vblanks < k.hi) {
          ++k.seconds;
          k.under += c.underruns - sec_from.underruns;
          k.silent += c.silent - sec_from.silent;
        }
      sec_from = c, sec_counted = sec;
    }
    t += 0.02;
    if (t > 2.0 * double(seconds) + 10) {
      printf("the model stopped: the guest does not get on\n");
      break;
    }
    if (out_path != nullptr && src_at >= src_end &&
        boundary::load(m.control->audio_written) == boundary::load(m.control->audio_read))
      break;
  }
  const audio::Counts c = audio::counts();
  printf("%s: %.1f s of output, underrun callbacks %u, gaps (stretches of silence) %d, silent "
         "%.2f %%, jumps %u, holds %u\n", argv[4], t, c.underruns, silences,
         100.0 * double(c.silent) / (t * 48000), c.jumps, c.holds);
  for (const Class& k : cls)
    if (k.seconds > 0 && out_path == nullptr)
      printf("  log seconds at %3.0f-%3.0f VB/s: %4d; underrun callbacks/s %5.1f, silence %5.1f %%\n",
             k.lo, k.hi, k.seconds, double(k.under) / k.seconds,
             100.0 * double(k.silent) / k.seconds / 48000);
  if (!delays.empty()) {
    std::vector<double> d = delays;
    std::sort(d.begin(), d.end());
    printf("  delay (ring + store at a callback's start, a wall second's mean): p50 %.1f ms, p95 "
           "%.1f, max %.1f; first %.1f, last %.1f\n", d[d.size() / 2], d[d.size() * 95 / 100],
           d.back(), delays.front(), delays.back());
  }
  if (!ratios.empty()) {
    double step = 0;
    int n = 0;
    for (size_t i = 1; i < ratios.size(); ++i) step += fabs(ratios[i] - ratios[i - 1]), ++n;
    std::vector<double> r = ratios;
    std::sort(r.begin(), r.end());
    printf("  ratio a wall second: min %.3f, p5 %.3f, p50 %.3f, max %.3f; mean change from one "
           "second to the next %.4f; seconds at 1.000: %zu of %zu\n", r[0], r[r.size() / 20],
           r[r.size() / 2], r.back(), n ? step / n : 0.0,
           size_t(std::count_if(r.begin(), r.end(), [](double v) { return v > 0.9995 && v < 1.0005; })),
           r.size());
    std::vector<double> d;
    for (size_t i = 1; i < ratios.size(); ++i)
      if (ratios[i] < 0.995 && ratios[i - 1] < 0.995) d.push_back(fabs(ratios[i] - ratios[i - 1]));
    std::sort(d.begin(), d.end());
    if (!d.empty())
      printf("  in slow seconds, the ratio's change from one to the next: p50 %.4f, p95 %.4f (%zu)\n",
             d[d.size() / 2], d[d.size() * 95 / 100], d.size());
  }
  static uint32_t times[cbtime::kBuckets];
  audio::callback_times(times);
  const cbtime::Stats st = cbtime::stats(times, nullptr);
  printf("  callback: p50 %u us, p95 %u us, max %u us over %u; largest step in the output %d, in "
         "the source %d\n", st.p50, st.p95, audio::callback_max_take(), st.count, max_step(out),
         max_step(src));
  audio::stop();
  if (out_path != nullptr) save_wav(out_path, out);
  return 0;
}
