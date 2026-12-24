// Host test of the app's audio sink (app/jni/audio.cpp): the very file the app runs, compiled
// against the AAudio and liblog stand-ins of tests/app/fake/ (tests/app/fake.h), with a real
// boundary file in the scratch directory. One case per process, since the sink is one global
// stream: t_audio_sink <case> <scratch dir>. Prints "PASS <case>" last, or "FAIL <case>: ..."
// and exits 1.
//   play       open, start, a callback on an empty ring (silence), three frames the guest wrote
//              (read), stop: the stream is closed and nothing runs
//   open-fails an openStream that fails: open() false, no stream
//   reopen     an error callback: the stream is closed and a new one opened and started; a late
//              error of the closed stream changes nothing
//   error-in-reopen  the reopened stream reports an error before the reopen has ended: one more
//              reopen (the sound would otherwise be lost for the rest of the run)
//   second-run open, an error and its reopen, stop; then open again (a second run in the same
//              process): the counts start at 0, and an error reopens again
//   late-error an error callback of the first run's stream that comes after stop() and after the
//              second run's open() (one in flight across the close): the second run's stream stays
//              open and running, nothing is reopened
//   late-error-reused  the same with the second stream at the first one's address (a freed
//              stream's memory reused): only the run the callback carries tells them apart
//   stop-in-reopen  stop() while a reopen is opening the new stream (held there 300 ms): stop()
//              returns with no stream open, and the next run's stream is left alone
//   pause      pause(): the stream stops being called; an error while paused reopens without
//              starting; resume() starts the new stream, and an error after it reopens started
//   reopen-reused  a reopen whose new stream has the old one's address; a late error of the old
//              stream then changes nothing (only the stream's serial tells them apart)
//   pause-next-run a run that ends paused; the next run's reopen after an error starts its stream
//   reopen-fails   the reopen's openStream fails: no stream, and stop() closes nothing twice
//   fade       a guest that writes a constant level: the sound never steps by more than one 5 ms
//              ramp's step - at the start, at pause() (a fade-out that reads at most the ramp's
//              sound from the ring, then silence, and pause() pauses and flushes only after a
//              buffer of it), at resume(), at an underrun and after it; a pause() whose stream
//              nobody calls returns at the wait's cap, and one of a paused stream at once
//   callback-times  the histogram's p50 / p95 on synthetic times, a time past its last bucket, the
//              exact max and its reset, the difference of two copies; the sink's 30 callbacks,
//              the last 5 slowed to 2 ms: each counted once, p95 and max at least 2 ms, p50 not
//   empty-resume    a pause uses the last available samples, then a silent first callback
//   stretch-full     a guest at full speed: the output is the resampled input, bit for bit
//   stretch-slow     a guest at 0.85: no gaps, the tone keeps its frequency, no step at a join
//   stretch-off      the same with set_stretch(false): the gaps of before
//   stretch-recover  full speed after 10 s at 0.8: the delay and the ratio go back
//   stretch-stop     a guest that stops for 1 s: one fade-out, one fade-in
//   stretch-window   the rate after a hold counts only arrivals since the release
//   stretch-limit    a guest at 0.35: silence held, not a gap each callback; back at full speed
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "audio.h"
#include "cbtime.h"
#include "fake.h"
#include "resample.h"
#include "stretch.h"

namespace {

int failures = 0;
const char* g_case = "";

void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL %s: %s\n", g_case, what);
  ++failures;
}

void sleep_ms(int ms) {
  struct timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
  nanosleep(&t, nullptr);
}

// The guest's side: one audio frame of value v into the ring.
bool guest_writes(boundary::Map& m, int16_t v) {
  static boundary::AudioWriter w;
  int16_t frame[boundary::kAudioFrameSamples * 2];
  for (int16_t& s : frame) s = v;
  return boundary::write_audio(m, w, frame) == boundary::Audio::kWritten;
}

// The output so far (left channel) and its largest step from one frame to the next, with silence
// before the first frame.
int g_last = 0, g_step = 0;
long g_frames = 0;
void track(const int16_t* out, int frames) {
  for (int i = 0; i < frames; ++i) {
    const int v = out[2 * i], d = v > g_last ? v - g_last : g_last - v;
    if (d > g_step) g_step = d;
    g_last = v;
    ++g_frames;
  }
}
bool pull_tracked(AAudioStream* s, int16_t* out, int frames) {
  if (!fake::pull(s, out, frames)) return false;
  track(out, frames);
  return true;
}
void* pause_thread(void* done) {
  audio::pause();
  static_cast<std::atomic<bool>*>(done)->store(true);
  return nullptr;
}

// --- the stretcher's cases ------------------------------------------------------------------

constexpr int kTone = 500, kAmp = 10000, kBurst = 960;

// The guest and the stream in virtual time: every 20 ms a callback; between them the guest's
// frames of one VBlank at `speed` times full speed, each with its audio (a 500 Hz sine, ring
// entries), written while the ring is below its high-water mark of 8 (it waits, else).
struct Rig {
  boundary::Map& m;
  AAudioStream* s;
  boundary::AudioWriter w;
  double t = 0, guest = 0, owed = 0;
  uint64_t n = 0;  // input samples made
  std::vector<int16_t> out;  // left channel
  void run(double seconds, double speed) {
    for (const double end = t + seconds; t < end - 1e-9; t += 0.02) {
      while (speed > 0 && guest <= t) {
        if (owed < 1) owed += 32728.0 / 160 / 59.83;
        while (owed >= 1) {
          if (boundary::load(m.control->audio_written) - boundary::load(m.control->audio_read) >= 8)
            break;
          int16_t f[320];
          for (int i = 0; i < 160; ++i, ++n)
            f[2 * i] = f[2 * i + 1] =
                int16_t(lround(kAmp * sin(2 * M_PI * kTone * double(n) / 32728)));
          boundary::write_audio(m, w, f);
          owed -= 1;
        }
        if (owed >= 1) break;  // waiting for the ring
        guest = std::max(guest, t - 0.02) + 1 / (59.83 * speed * (speed >= 1 ? 1.5 : 1));
      }
      if (speed <= 0) guest = t + 0.02;
      int16_t b[2 * kBurst];
      if (!fake::pull(s, b, kBurst)) return;
      for (int i = 0; i < kBurst; ++i) out.push_back(b[2 * i]);
    }
  }
  // Largest step between neighbouring frames from `from` seconds on.
  int step(double from) const {
    int most = 0;
    for (size_t i = size_t(from * 48000) + 1; i < out.size(); ++i)
      most = std::max(most, abs(out[i] - out[i - 1]));
    return most;
  }
  // Stretches of silence of 2 ms or more from `from` seconds on, and their frames.
  int gaps(double from, size_t* frames = nullptr) const {
    int n_gaps = 0;
    size_t run_len = 0, total = 0;
    for (size_t i = size_t(from * 48000); i <= out.size(); ++i) {
      if (i < out.size() && out[i] == 0 && (i == 0 || out[i - 1] == 0)) {
        ++run_len;
        continue;
      }
      if (run_len >= 96) ++n_gaps, total += run_len;
      run_len = 0;
    }
    if (frames != nullptr) *frames = total;
    return n_gaps;
  }
  // The tone's frequency between two times: rising zero crossings, interpolated.
  double pitch(double from, double to) const {
    double first = -1, last = -1;
    int count = 0;
    for (size_t i = size_t(from * 48000) + 1; i < size_t(to * 48000) && i < out.size(); ++i)
      if (out[i - 1] < 0 && out[i] >= 0) {
        const double at = double(i - 1) + double(-out[i - 1]) / double(out[i] - out[i - 1]);
        if (first < 0) first = at;
        else ++count;
        last = at;
      }
    return count > 0 ? count * 48000 / (last - first) : 0;
  }
};

// The delay over a stretch of a run, ms: what waited at the callbacks' starts.
double delay_ms(const audio::Counts& a, const audio::Counts& b) {
  return b.ahead_n > a.ahead_n
             ? double(b.ahead_sum - a.ahead_sum) / double(b.ahead_n - a.ahead_n) / 32.728
             : 0;
}
double ratio(const audio::Counts& a, const audio::Counts& b) {
  return b.src_out > a.src_out ? double(int64_t(b.src_in - a.src_in)) / double(b.src_out - a.src_out)
                               : 0;
}

// The largest step of the sine at 48000 Hz, and a little for rounding and the crossfades.
const int kToneStep = int(kAmp * 2 * M_PI * kTone / 48000) * 11 / 10;

// At two ring entries per callback, start a second hold and keep
// the fill high enough that only the arrival rate controls release.
void stretch_recheck() {
  stretch::Stretcher s;
  constexpr uint32_t need = 2 * stretch::kFrame, full = 8 * stretch::kFrame;
  uint32_t arrived = full;
  s.steer(full, need, arrived);
  s.steer(0, need, arrived);
  s.ran_out();
  arrived += full;
  check(s.steer(full, need, arrived), "a first hold lasted past the refill");
  auto short_run = [&] {
    s.steer(0, need, arrived);
    s.ran_out();
    check(s.held(), "a second shortage did not start a hold");
  };
  auto tick = [&](uint32_t entries) {
    arrived += entries * stretch::kFrame;
    return s.steer(full, need, arrived);
  };

  short_run();
  // A quarter second takes 26 callbacks here. 33/52 is too slow.
  // Three more full callbacks raise that to 39/58, just over kRatioBack.
  for (int i = 0; i < 26; ++i)
    check(!tick(i < 7 ? 2 : 1), "released before a full window reached the recovery rate");
  check(!tick(2) && !tick(2), "released below the recovery rate");
  check(tick(2), "a recovered stream waited for another quarter second");
  if (s.held()) return;

  short_run();
  for (int i = 0; i < 25; ++i)
    check(!tick(2), "the previous hold contributed to the next rate check");
  check(tick(2), "a new hold did not recognise a full window at normal speed");
}

// Drive just the arrival counter. Hold the fill above the recovery threshold
// so only the rate decides when stretching ends.
void stretch_window() {
  stretch::Stretcher s;
  constexpr uint32_t need = 2 * stretch::kFrame, full = 8 * stretch::kFrame;
  constexpr uint32_t second = (stretch::kRate + need - 1) / need;
  uint32_t arrived = 0u - 3 * full;  // wrap during the second hold
  s.steer(full, need, arrived);
  s.steer(0, need, arrived);
  s.ran_out();
  check(s.held(), "running out did not start a hold");
  arrived += full;
  check(s.steer(full, need, arrived), "a first shortage delayed a full buffer");

  s.steer(0, need, arrived);
  s.ran_out();
  constexpr uint32_t waiting = 3;
  arrived += waiting * stretch::kFrame;
  check(!s.steer(waiting * stretch::kFrame, need, arrived), "no hold after a second shortage");
  // A writer refills every slot. The callback must still return after the
  // entries it saw on arrival. Bound the writer too so a failure terminates.
  uint32_t pulls = 0;
  auto refill = [&](int16_t* f) {
    if (pulls == 2 * waiting) return false;
    ++pulls;
    std::fill_n(f, 2 * stretch::kFrame, 0);
    return true;
  };
  s.take_ahead(refill, waiting);
  check(pulls == waiting, "a held callback also drained the producer's refills");
  for (uint32_t i = 1; s.held() && i <= second; ++i) {
    arrived += need;
    s.steer(std::min(i * need, full), need, arrived);
  }
  check(!s.held() && s.engaged(), "the recovered stream did not start stretching");

  // Nine entries in five callbacks at two entries per callback is 90%.
  for (uint32_t i = 0; i < second; ++i) {
    arrived += i % 5 == 0 ? stretch::kFrame : need;
    s.steer(full, need, arrived);
  }
  check(s.engaged(), "arrivals during the hold made a slow guest look full speed");
  for (uint32_t i = 0; i < second; ++i) {
    check(s.engaged(), "stretching ended before a second at full speed");
    arrived += need;
    s.steer(full, need, arrived);
  }
  check(!s.engaged(), "a full second at full speed did not end stretching");
}

void stretch_case(const char* name, boundary::Map& m) {
  const bool off = strcmp(name, "stretch-off") == 0;
  audio::set_stretch(!off);
  check(audio::open() && audio::start(&m), "open() or start() refused");
  boundary::store(m.control->run_state, boundary::kRunning);
  Rig r{m, fake::stream_last(), {}, 0, 0, 0, 0, {}};
  r.owed = 8;  // the ring is full before the first callback
  char what[200];
  auto report = [&](bool ok, const char* text, double v) {
    snprintf(what, sizeof what, "%s: %g", text, v);
    check(ok, what);
  };
  if (strcmp(name, "stretch-full") == 0) {
    // At full speed the sink's output is the resampled input, bit for bit.
    r.run(10, 1);
    resample::Linear rs;
    resample::init(&rs, 32728, 48000);
    std::vector<int16_t> in, want(2 * r.out.size());
    for (uint64_t i = 0; i < r.n; ++i) {
      const int16_t v = int16_t(lround(kAmp * sin(2 * M_PI * kTone * double(i) / 32728)));
      in.push_back(v), in.push_back(v);
    }
    size_t used = 0;
    const size_t made = resample::run(&rs, in.data(), r.n, want.data(), r.out.size(), &used);
    size_t differ = 0;
    for (size_t i = 240; i < r.out.size() && i < made; ++i) differ += r.out[i] != want[2 * i];
    report(differ == 0, "frames at full speed that are not the resampled input", double(differ));
    const audio::Counts c = audio::counts();
    check(c.jumps == 0 && c.holds == 0 && c.underruns == 0, "the stretcher was not out of the way");
  } else if (strcmp(name, "stretch-slow") == 0 || off) {
    r.run(2, 1);
    r.run(2, 0.85);  // settling
    const audio::Counts a = audio::counts();
    r.run(10, 0.85);
    const audio::Counts b = audio::counts();
    const double f = r.pitch(4, 14);
    size_t silent = 0;
    const int gaps = r.gaps(4, &silent);
    printf("%s: %d gaps, %zu frames of silence, %.2f Hz, ratio %.3f, delay %.1f ms, step %d\n",
           name, gaps, silent, f, ratio(a, b), delay_ms(a, b), r.step(4));
    if (off) {
      check(gaps > 100 && b.jumps == 0, "with the stretcher off a slow guest has no gaps");
    } else {
      report(gaps == 0, "gaps at 0.85 of full speed", gaps);
      report(fabs(f - kTone) < 2.5, "the tone's frequency", f);
      report(fabs(ratio(a, b) - 0.85) < 0.02, "the ratio", ratio(a, b));
      report(delay_ms(a, b) < 100, "the delay, ms", delay_ms(a, b));
      report(r.step(4) <= kToneStep, "a step at a join", r.step(4));
    }
  } else if (strcmp(name, "stretch-recover") == 0) {
    r.run(3, 1);
    const audio::Counts a = audio::counts();
    r.run(2, 1);
    const audio::Counts b = audio::counts();
    r.run(10, 0.8);
    r.run(5, 1);
    const audio::Counts c = audio::counts();
    r.run(5, 1);
    const audio::Counts d = audio::counts();
    printf("%s: delay %.1f ms before, %.1f ms after; ratio after %.4f; step %d\n", name,
           delay_ms(a, b), delay_ms(c, d), ratio(c, d), r.step(1));
    report(delay_ms(c, d) < delay_ms(a, b) + 17, "the delay did not go back", delay_ms(c, d));
    report(ratio(c, d) > 0.999 && ratio(c, d) < 1.001, "the ratio after", ratio(c, d));
    check(d.jumps == c.jumps, "jumps at full speed after the slow stretch");
    report(r.step(1) <= kToneStep, "a step", r.step(1));
  } else if (strcmp(name, "stretch-stop") == 0) {
    r.run(2, 1);
    r.run(1, 0);  // a room is loaded
    r.run(3, 1);
    size_t silent = 0;
    const int gaps = r.gaps(1, &silent);
    printf("%s: %d gaps, %.0f ms of silence, step %d\n", name, gaps, double(silent) / 48, r.step(1));
    report(gaps == 1, "a stop is not one fade-out and one fade-in", gaps);
    report(silent > 40000 && silent < 52000, "the silence of a 1 s stop, frames", double(silent));
    report(r.step(1) <= kToneStep, "a step", r.step(1));
  } else if (strcmp(name, "stretch-limit") == 0) {
    // Below the limit: silence with fades, no run of short gaps, and back when the guest is.
    r.run(2, 1);
    r.run(10, 0.35);
    const int slow = r.gaps(4);
    r.run(3, 1);
    size_t silent = 0;
    r.gaps(14, &silent);
    printf("%s: %d gaps in 8 s at 0.35, step %d\n", name, slow, r.step(1));
    report(slow <= 24, "gaps below the limit", slow);
    check(silent == 0, "the sound did not come back at full speed");
    report(r.step(1) <= kToneStep, "a step", r.step(1));
  }
  audio::stop();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: t_audio_sink <case> <scratch dir>\n");
    return 2;
  }
  g_case = argv[1];
  char path[1024];
  snprintf(path, sizeof path, "%s/%s.bin", argv[2], g_case);
  boundary::Map m;
  const char* why = "";
  if (!boundary::create(path, 100, &m, &why, true, 8)) {
    printf("FAIL %s: boundary: %s\n", g_case, why);
    return 1;
  }
  static int16_t out[2 * 4096];

  if (strcmp(g_case, "play") == 0) {
    check(audio::open(), "open() refused");
    check(fake::streams_open() == 1 && fake::streams_running() == 0, "open() did not open one stream");
    check(audio::start(&m), "start() refused");
    AAudioStream* s = fake::stream_last();
    check(fake::streams_running() == 1, "start() did not start the stream");
    memset(out, 0x55, sizeof out);
    check(fake::pull(s, out, 960), "the stream refused a callback");
    bool silent = true;
    for (int i = 0; i < 2 * 960; ++i) silent = silent && out[i] == 0;
    check(silent && audio::counts().read == 0, "a callback on an empty ring is not silence");
    for (int i = 0; i < 3; ++i) check(guest_writes(m, 1000), "the guest could not write a frame");
    check(fake::pull(s, out, 960), "the stream refused a callback");
    check(audio::counts().read == 3, "the callback did not read the three frames");
    audio::stop();
    check(fake::stream_closed(s) && fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "callback-times") == 0) {
    // The histogram and its quantiles on synthetic times, then the sink's own callbacks: each one
    // counted once, a slow one's time among them and in the max.
    static cbtime::Histogram h;
    for (int i = 0; i < 90; ++i) h.add(5400);    // 5 us
    for (int i = 0; i < 6; ++i) h.add(80000);    // 80 us
    for (int i = 0; i < 4; ++i) h.add(999);      // 0 us
    h.add(20000000);                             // 20 ms: the last bucket, the exact max
    static uint32_t a[cbtime::kBuckets], b[cbtime::kBuckets];
    h.copy(a);
    const cbtime::Stats s = cbtime::stats(a, nullptr);
    check(s.count == 101 && s.p50 == 5 && s.p95 == 80, "p50 / p95 of 101 synthetic times");
    check(a[cbtime::kBuckets - 1] == 1 && h.take_max() == 20000 && h.take_max() == 0,
          "a time past the last bucket not counted there, or the max not exact and reset");
    for (int i = 0; i < 10; ++i) h.add(300000);  // 300 us, after the copy
    h.copy(b);
    const cbtime::Stats d = cbtime::stats(b, a);
    check(d.count == 10 && d.p50 == 300 && d.p95 == 300, "the difference of two copies");
    check(cbtime::stats(a, a).count == 0, "no callback between equal copies");
    // The sink: 30 callbacks, the last 5 of them 2 ms each.
    check(audio::open() && audio::start(&m), "open() or start() refused");
    AAudioStream* st = fake::stream_last();
    audio::callback_times(a);
    audio::callback_max_take();
    for (int i = 0; i < 25; ++i) check(fake::pull(st, out, 96), "the stream refused a callback");
    fake::callback_delay_us(2000);
    for (int i = 0; i < 5; ++i) check(fake::pull(st, out, 96), "the stream refused a callback");
    fake::callback_delay_us(0);
    audio::callback_times(b);
    const cbtime::Stats c = cbtime::stats(b, a);
    const uint32_t mx = audio::callback_max_take();
    printf("%s: %u callbacks, p50 %u us, p95 %u us, max %u us\n", g_case, c.count, c.p50, c.p95,
           mx);
    check(c.count == 30, "not every callback counted once");
    check(c.p95 >= 2000 && mx >= 2000 && mx < 1000000, "the slow callbacks' time not counted");
    check(c.p50 < 2000, "the fast callbacks counted as slow");
    audio::stop();
  } else if (strcmp(g_case, "open-fails") == 0) {
    fake::fail_opens(1);
    check(!audio::open(), "open() accepted a stream that did not open");
    check(fake::streams_open() == 0, "a stream is open");
    check(fake::log_lines("AUDIO FAIL AAudioStreamBuilder_openStream") == 1, "no line names the failure");
    check(!audio::start(&m), "start() without a stream succeeded");
    audio::stop();
  } else if (strcmp(g_case, "reopen") == 0) {
    check(audio::open() && audio::start(&m), "open() or start() refused");
    check(fake::fire_error(fake::stream_at(0)), "the error callback was refused");
    check(fake::log_wait("AUDIO reopened after an error", 2000) != nullptr, "no reopen");
    sleep_ms(50);
    check(fake::stream_closed(fake::stream_at(0)), "the stream with the error is still open");
    check(fake::streams_opened() == 2 && fake::streams_running() == 1,
          "the reopened stream is not the one running");
    check(audio::counts().reopened == 1, "counts().reopened is not 1");
    // An error of the stream already replaced (one in flight across its close) does nothing to the
    // new stream.
    fake::fire_error_late(0);
    sleep_ms(100);
    check(fake::streams_opened() == 2 && !fake::stream_closed(fake::stream_at(1)),
          "a late error of the replaced stream replaced the new one");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "error-in-reopen") == 0) {
    // The reopened stream reports an error while the reopen that opened it still runs (here from
    // inside its requestStart). That error must bring a further reopen.
    fake::on_start([](AAudioStream* s) {
      static bool fired = false;
      if (s == fake::stream_at(1) && !fired) {
        fired = true;
        fake::fire_error(s);
      }
    });
    check(audio::open() && audio::start(&m), "open() or start() refused");
    check(fake::fire_error(fake::stream_at(0)), "the error callback was refused");
    int at = -1;
    check(fake::log_wait("AUDIO reopened after an error", 2000, 0, &at) != nullptr, "no reopen");
    check(fake::log_wait("AUDIO reopened after an error", 2000, at + 1) != nullptr,
          "the error of the reopened stream brought no second reopen");
    sleep_ms(50);
    check(fake::streams_opened() == 3 && fake::stream_closed(fake::stream_at(1)) &&
              fake::streams_running() == 1 && !fake::stream_closed(fake::stream_at(2)),
          "the stream that runs is not the one opened after the second error");
    check(audio::counts().reopened == 2, "counts().reopened is not 2");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "second-run") == 0) {
    int at = -1;
    for (int run = 0; run < 2; ++run) {
      check(audio::open() && audio::start(&m), "open() or start() refused");
      check(audio::counts().reopened == 0, "a run's counts do not start at 0");
      check(fake::fire_error(fake::stream_last()), "the error callback was refused");
      check(fake::log_wait("AUDIO reopened after an error", 2000, at + 1, &at) != nullptr,
            run == 0 ? "no reopen in the first run" : "no reopen in the second run");
      sleep_ms(50);
      check(audio::counts().reopened == 1, "counts().reopened is not 1");
      audio::stop();
      check(fake::streams_open() == 0, "stop() left a stream open");
    }
  } else if (strcmp(g_case, "late-error") == 0 || strcmp(g_case, "late-error-reused") == 0) {
    fake::reuse_closed(strcmp(g_case, "late-error-reused") == 0);
    check(audio::open() && audio::start(&m), "open() or start() refused");
    AAudioStream* first = fake::stream_last();
    audio::stop();
    check(audio::open() && audio::start(&m), "the second run's open() or start() refused");
    AAudioStream* second = fake::stream_last();
    check((first == second) == (strcmp(g_case, "late-error-reused") == 0),
          "the second stream's address is not the one the case wants");
    fake::fire_error_late(0);
    sleep_ms(300);
    check(!fake::stream_closed(second) && fake::streams_running() == 1,
          "a late error of the first run's stream closed the second run's stream");
    check(fake::streams_opened() == 2 && fake::log_lines("AUDIO reopened") == 0,
          "a late error of the first run's stream reopened a stream");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "stop-in-reopen") == 0) {
    fake::on_open([](int n) {
      if (n == 1) sleep_ms(300);  // the reopen's openStream (stream 1) is held here
    });
    check(audio::open() && audio::start(&m), "open() or start() refused");
    check(fake::fire_error(fake::stream_at(0)), "the error callback was refused");
    sleep_ms(50);
    audio::stop();
    check(fake::streams_open() == 0, "stop() returned with a stream open");
    check(audio::open() && audio::start(&m), "the next run's open() or start() refused");
    AAudioStream* next = fake::stream_last();
    sleep_ms(400);
    check(!fake::stream_closed(next) && fake::streams_running() == 1,
          "the next run's stream was closed by the last run's reopen");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "pause") == 0) {
    check(audio::open() && audio::start(&m), "open() or start() refused");
    AAudioStream* s = fake::stream_last();
    audio::pause();
    check(fake::pauses() == 1 && fake::streams_running() == 0, "pause() did not pause the stream");
    check(!fake::pull(s, out, 960), "a paused stream was called");
    check(fake::fire_error(s), "the error callback was refused");
    check(fake::log_wait("AUDIO reopened after an error, paused", 2000) != nullptr,
          "no reopen during the pause, or it started the stream");
    sleep_ms(50);
    check(fake::streams_opened() == 2 && fake::streams_open() == 1 && fake::streams_running() == 0,
          "the stream reopened during the pause is not open and paused");
    audio::resume();
    check(fake::streams_running() == 1 && fake::pull(fake::stream_last(), out, 960),
          "resume() did not start the reopened stream");
    int at = -1;
    fake::log_wait("AUDIO reopened after an error, paused", 0, 0, &at);
    check(fake::fire_error(fake::stream_last()), "the error callback was refused");
    check(fake::log_wait("AUDIO reopened after an error: requestStart", 2000, at + 1) != nullptr,
          "an error after resume() reopened the stream without starting it");
    sleep_ms(50);
    check(fake::streams_opened() == 3 && fake::streams_running() == 1,
          "the stream reopened after resume() is not running");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "reopen-reused") == 0) {
    fake::reuse_closed(true);
    check(audio::open() && audio::start(&m), "open() or start() refused");
    check(fake::fire_error(fake::stream_at(0)), "the error callback was refused");
    check(fake::log_wait("AUDIO reopened after an error", 2000) != nullptr, "no reopen");
    sleep_ms(50);
    check(fake::stream_at(1) == fake::stream_at(0), "the reopened stream is not at the old address");
    fake::fire_error_late(0);
    sleep_ms(200);
    check(fake::streams_opened() == 2 && fake::streams_running() == 1 &&
              fake::log_lines("AUDIO reopened") == 1,
          "a late error of the replaced stream replaced the new one at its address");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "pause-next-run") == 0) {
    check(audio::open() && audio::start(&m), "open() or start() refused");
    audio::pause();
    audio::stop();
    check(audio::open() && audio::start(&m), "the next run's open() or start() refused");
    check(fake::fire_error(fake::stream_last()), "the error callback was refused");
    check(fake::log_wait("AUDIO reopened after an error: requestStart", 2000) != nullptr,
          "the next run's reopen did not start its stream (the last run's pause was kept)");
    sleep_ms(50);
    check(fake::streams_running() == 1, "the next run's reopened stream is not running");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "reopen-fails") == 0) {
    check(audio::open() && audio::start(&m), "open() or start() refused");
    fake::fail_opens(1);
    check(fake::fire_error(fake::stream_at(0)), "the error callback was refused");
    check(fake::log_wait("AUDIO the stream could not be reopened", 2000) != nullptr,
          "no line names the failed reopen");
    sleep_ms(50);
    check(fake::streams_open() == 0, "a stream is open after the failed reopen");
    audio::pause();
    audio::resume();
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "fade") == 0 || strcmp(g_case, "empty-resume") == 0) {
    // 1000 at 32728 Hz, resampled to 48000: 240 output frames of ramp step 1000/240 (5 at most).
    const int kStep = 1000 / 240 + 2;
    check(audio::open() && audio::start(&m), "open() or start() refused");
    AAudioStream* s = fake::stream_last();
    // Five entries yield ceil((5 * 160 - 1) * 48000 / 32728) = 1172 frames
    // (resample.h). Leave exactly the last 240 to the fade in the empty case.
    const bool empty = strcmp(g_case, "empty-resume") == 0;
    const int first = empty ? 1172 - 240 : 960;
    for (int i = 0; i < (empty ? 5 : 8); ++i)
      check(guest_writes(m, 1000), "the guest could not write a frame");
    check(pull_tracked(s, out, first), "the stream refused a callback");
    check(out[0] == 0 && out[2 * 300] == 1000 && out[2 * (first - 1)] == 1000,
          "the start did not ramp up from 0 to the level within 5 ms");
    if (!empty) {
      while (guest_writes(m, 1000)) {
      }
    }
    const uint32_t read0 = audio::counts().read;
    std::atomic<bool> paused{false};
    pthread_t t;
    pthread_create(&t, nullptr, pause_thread, &paused);
    sleep_ms(30);  // pause() has asked for the fade-out
    check(pull_tracked(s, out, 960), "the stream refused a callback in the fade-out");
    check(out[2 * 239] < kStep && out[2 * 240] == 0 && out[2 * 959] == 0,
          "the fade-out did not reach silence in 5 ms");
    check(audio::counts().read - read0 <= 2, "the fade-out read more of the ring than its ramp");
    sleep_ms(30);
    check(!paused.load() && fake::pauses() == 0, "the stream was paused before a buffer of silence");
    for (int i = 0; i < 10 && !paused.load(); ++i) {
      pull_tracked(s, out, 960);
      sleep_ms(20);
    }
    pthread_join(t, nullptr);
    check(paused.load() && fake::pauses() == 1 && fake::flushes() == 1,
          "pause() did not pause and flush the stream after the fade-out");
    check(fake::log_lines("AUDIO the sound faded out in") == 1, "no line for the fade-out");
    check(audio::counts().read - read0 <= 2 && audio::counts().underruns == 0,
          "the fade-out's silence read the ring or counted as an underrun");
    check(!fake::pull(s, out, 960), "a paused stream was called");
    audio::resume();
    if (empty) {
      check(pull_tracked(s, out, 960), "the stream refused a callback after resume()");
      check(std::all_of(out, out + 2 * 960, [](int16_t v) { return v == 0; }),
            "an empty stream replayed the pre-pause level");
      for (int i = 0; i < 8; ++i) check(guest_writes(m, 1000), "the guest could not refill");
    }
    check(pull_tracked(s, out, 960), "the stream refused a callback after resume()");
    check(out[0] == 0 && out[2 * 300] == 1000, "resume() did not ramp up from 0");
    // An underrun: the ring runs dry, the end of the sound ramps down; the next sound ramps up.
    for (int i = 0; i < 4; ++i) pull_tracked(s, out, 960);
    check(g_last == 0, "the ring did not run dry");  // (no guest runs: no underrun is counted)
    for (int i = 0; i < 8; ++i) guest_writes(m, 1000);
    check(pull_tracked(s, out, 960) && out[2 * 959] == 1000, "no sound after the underrun");
    char what[200];
    snprintf(what, sizeof what, "the sound stepped by %d (more than a ramp's %d) in %ld frames",
             g_step, kStep, g_frames);
    check(g_step <= kStep, what);
    // A started stream nobody calls: pause() waits the cap; a paused one is not waited for.
    timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    audio::pause();
    clock_gettime(CLOCK_MONOTONIC, &b);
    const double waited = double(b.tv_sec - a.tv_sec) + double(b.tv_nsec - a.tv_nsec) / 1e9;
    check(waited >= 0.2 && waited < 1.0, "pause() of a stream nobody calls did not end at the cap");
    clock_gettime(CLOCK_MONOTONIC, &a);
    audio::pause();
    clock_gettime(CLOCK_MONOTONIC, &b);
    check(double(b.tv_sec - a.tv_sec) + double(b.tv_nsec - a.tv_nsec) / 1e9 < 0.05,
          "pause() of a paused stream waited");
    audio::stop();
    check(fake::streams_open() == 0, "stop() left a stream open");
  } else if (strcmp(g_case, "stretch-window") == 0) {
    stretch_window();
    stretch_recheck();
  } else if (strncmp(g_case, "stretch-", 8) == 0) {
    stretch_case(g_case, m);
  } else {
    printf("FAIL %s: no such case\n", g_case);
    return 2;
  }
  check(fake::calls_after_close() == 0, "a callback was asked of a closed stream");
  if (failures != 0) return 1;
  printf("PASS %s\n", g_case);
  return 0;
}
