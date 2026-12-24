// msr-linux's audio sink on the host (app/linux/audio_alsa.cpp over a fake ALSA PCM, pcm.h)
// with a real boundary file and a guest thread writing the ring as boundary.h's write_audio does.
// The fake device plays its buffer in real time at the rate it opened with, so a blocking write
// waits as ALSA's does. Cases, in this order in one process (the sink is one global stream; the
// later cases are also each a further run in the same process):
//   unconfigured  open() before configure(): refused by name
//   open-fails    the device refuses to open: open() false, the device named, nothing started
//   bad-params    a device that opens with a buffer below its period: refused, the device closed
//   pace          the guest writes as fast as the ring lets it: the sink reads it at the DSP's real
//                 rate (204.55 audio frames a second, +-10 %) - the sink's real-time clock -
//                 with no underrun; the sound is the guest's level after a fade-in with no step;
//                 stop() ends the thread (no write after it) and closes the device
//   underrun      the guest stops writing while it runs: underruns and silence counted, the sound
//                 ramped down (no step), then faded in when it writes again
//   xrun          the device underruns once (-EPIPE): recovered, counted as an xrun, the sound goes on
//   dead          a write the device cannot recover from: named once, the ring still read at the
//                 device's rate (the guest stays paced), each period counted as silence
//   pause         pause() fades out (no step), the stream dropped once, no ring read while paused,
//                 resume() prepares it and the sound comes back faded in
// Edge cases:
//   startup       the ring empty before the guest's first frame, and empty again once the guest has
//                 stopped running: neither counted as an underrun
//   rate-32000    a device that opens at 32000 Hz, not 48000: the guest still paced at 204.55 +-10 % (the
//                 resampler runs to the rate got; at 44100 a resampler to 48000 stays inside +-10 %)
//   period-buffer a buffer of exactly one period opens (only a buffer below it is refused)
//   big-period    a device whose period exceeds the sink's largest write: writes capped at 1024, and
//                 lower where the rate would take more ring samples than the stretcher counts on;
//                 a rate at which no write is small enough refused
//   pause-played  the fade-out has been played, not only written, before the drop discards the buffer
// The stretcher's cases (t_audio_sink's), in virtual time: the fake takes one period each time the
// test lets it, and the guest writes in between.
//   stretch-full     a guest at full speed: the output is the resampled input, bit for bit
//   stretch-slow     a guest at 0.85: no gaps, the tone keeps its frequency, no step at a join
//   stretch-off      the same with set_stretch(false): the gaps of before
//   stretch-recover  full speed after 10 s at 0.8: the delay and the ratio go back
//   stretch-stop     a guest that stops for 1 s: one fade-out, one fade-in
//   stretch-limit    a guest at 0.35: silence held, not a gap each period; back at full speed
//   stretch-resume   a guest at 0.85, the device's underrun and a pause with a refill of the whole
//                    buffer after each: no step, no gap but the pause's
// Usage: t_linux_audio <scratch dir>; prints "PASS linux_audio" last.
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

#include "audio.h"
#include "audio_linux.h"
#include "pcm.h"
#include "resample.h"

namespace {

std::mutex g_log_mu;
std::vector<std::string> g_log;
int g_fail = 0;
const char* g_case = "";

void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL %s: %s\n", g_case, what);
  ++g_fail;
}
bool logged(const char* part) {
  std::lock_guard<std::mutex> l(g_log_mu);
  for (const std::string& s : g_log)
    if (s.find(part) != std::string::npos) return true;
  return false;
}

uint64_t now_ns() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}
void sleep_ms(int ms) {
  struct timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
  nanosleep(&t, nullptr);
}

}  // namespace

void app_log(const char* fmt, ...) {
  char line[1024];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  std::lock_guard<std::mutex> l(g_log_mu);
  g_log.push_back(line);
}

namespace {

// --- the fake device ---------------------------------------------------------------------------
struct Fake {
  std::mutex mu;
  // What the next open() does: its result and the values it gives.
  int open_result = 0;
  pcm::Params give;
  // The open stream.
  bool open = false, started = false;
  pcm::Params got;
  double level = 0;       // frames in the buffer
  uint64_t last = 0;      // when `level` was last brought up to date
  std::vector<int16_t> left;  // every frame written, its left channel
  int epipe = 0;          // writes still to fail with -EPIPE
  bool broken = false;    // every write fails with -EIO
  int recover_result = 0;
  int writes = 0, recovers = 0, drops = 0, prepares = 0, closes = 0;
  unsigned long max_write = 0;  // the most frames one write was given
  size_t played_at_drop = 0;    // frames of `left` played (not discarded) at the last drop
  // Stepped: no clock; a write is taken whole when `allowed` lets it, and waits otherwise.
  bool stepped = false, waiting = false;
  int allowed = 0;
  std::condition_variable cv;
  void update() {  // the device plays in real time once started; an empty buffer stops it
    const uint64_t t = now_ns();
    if (started) {
      level -= double(t - last) * got.rate / 1e9;
      if (level <= 0) level = 0, started = false;
    }
    last = t;
  }
};
Fake g_fake;

int f_open(void*, const char* name, const pcm::Params& want, pcm::Params* got, char* err, size_t n) {
  std::lock_guard<std::mutex> l(g_fake.mu);
  if (g_fake.open_result < 0) {
    snprintf(err, n, "snd_pcm_open: no such device %s", name);
    return g_fake.open_result;
  }
  pcm::Params p = want;
  if (g_fake.give.rate != 0) p = g_fake.give;
  *got = p;
  g_fake.got = p, g_fake.open = true, g_fake.started = false, g_fake.level = 0;
  g_fake.left.clear();
  return 0;
}
long f_write(void*, const int16_t* data, unsigned long frames) {
  for (;;) {
    {
      std::unique_lock<std::mutex> l(g_fake.mu);
      ++g_fake.writes;
      g_fake.max_write = std::max(g_fake.max_write, frames);
      if (!g_fake.open) return -EBADFD;
      if (g_fake.broken) return -EIO;
      if (g_fake.epipe > 0) {
        --g_fake.epipe;
        return -EPIPE;
      }
      if (g_fake.stepped) {
        g_fake.waiting = true;
        g_fake.cv.notify_all();
        g_fake.cv.wait(l, [] { return g_fake.allowed > 0 || !g_fake.stepped; });
        g_fake.waiting = false;
        if (g_fake.stepped) --g_fake.allowed;
        for (unsigned long i = 0; i < frames; ++i) g_fake.left.push_back(data[2 * i]);
        return long(frames);
      }
      g_fake.update();
      const double space = double(g_fake.got.buffer) - g_fake.level;
      if (space >= 1) {
        const unsigned long k = std::min<unsigned long>(frames, (unsigned long)space);
        for (unsigned long i = 0; i < k; ++i) g_fake.left.push_back(data[2 * i]);
        g_fake.level += double(k);
        if (!g_fake.started && g_fake.level >= double(g_fake.got.buffer)) g_fake.started = true;
        return long(k);
      }
    }
    sleep_ms(1);  // the buffer is full: a blocking write waits
  }
}
int f_recover(void*, int) {
  std::lock_guard<std::mutex> l(g_fake.mu);
  ++g_fake.recovers;
  if (g_fake.recover_result == 0) g_fake.started = false, g_fake.level = 0;
  return g_fake.recover_result;
}
int f_drop(void*) {
  std::lock_guard<std::mutex> l(g_fake.mu);
  ++g_fake.drops;
  g_fake.update();
  g_fake.played_at_drop = g_fake.left.size() - size_t(g_fake.level + 0.5);
  g_fake.started = false, g_fake.level = 0;
  return 0;
}
int f_prepare(void*) {
  std::lock_guard<std::mutex> l(g_fake.mu);
  ++g_fake.prepares;
  return 0;
}
void f_close(void*) {
  std::lock_guard<std::mutex> l(g_fake.mu);
  ++g_fake.closes;
  g_fake.open = false;
}
const char* f_text(int err) { return strerror(-err); }

void fake_reset() {
  std::lock_guard<std::mutex> l(g_fake.mu);
  g_fake.open_result = 0, g_fake.give = pcm::Params();
  g_fake.epipe = 0, g_fake.broken = false, g_fake.recover_result = 0;
  g_fake.writes = g_fake.recovers = g_fake.drops = g_fake.prepares = g_fake.closes = 0;
  g_fake.max_write = 0, g_fake.played_at_drop = 0;
  g_fake.stepped = g_fake.waiting = false, g_fake.allowed = 0;
}
int fake_writes() {
  std::lock_guard<std::mutex> l(g_fake.mu);
  return g_fake.writes;
}
std::vector<int16_t> fake_left() {
  std::lock_guard<std::mutex> l(g_fake.mu);
  return g_fake.left;
}

// The largest step from one written frame to the next, from silence before the first; and the
// first frame at `level`.
int largest_step(const std::vector<int16_t>& v) {
  int last = 0, step = 0;
  for (int16_t s : v) {
    const int d = s > last ? s - last : last - s;
    if (d > step) step = d;
    last = s;
  }
  return step;
}
// A fade from silence to 1000 over 5 ms (240 frames at 48 kHz) steps by ~4; a hard start by 1000.
constexpr int kLevel = 1000, kNoClick = 50;

// --- the guest -------------------------------------------------------------------------------
struct Guest {
  boundary::Map* m = nullptr;
  std::atomic<bool> writing{true};  // false: the guest writes nothing (and does not wait)
  std::atomic<bool> quit{false};
  std::atomic<uint32_t> written{0};
  pthread_t t;
};
void* guest_main(void* p) {
  Guest* g = static_cast<Guest*>(p);
  boundary::AudioWriter w;
  int16_t frame[boundary::kAudioFrameSamples * 2];
  for (int16_t& s : frame) s = kLevel;
  while (!g->quit.load()) {
    if (!g->writing.load()) {
      sleep_ms(1);
      continue;
    }
    const boundary::Audio r = boundary::write_audio(*g->m, w, frame);
    if (r == boundary::Audio::kWritten) g->written.fetch_add(1);
    else if (r == boundary::Audio::kStop) break;
  }
  return nullptr;
}

struct Run {
  boundary::Map m;
  Guest g;
  bool ok = false;
  Run(const char* dir, const char* name, int high_water = 8) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.bin", dir, name);
    const char* why = "";
    ok = boundary::create(path, 100, &m, &why, true, high_water);
    if (!ok) printf("FAIL %s: boundary: %s\n", name, why);
    boundary::store(m.control->run_state, boundary::kRunning);  // the guest runs
    g.m = &m;
  }
  void guest_start() { pthread_create(&g.t, nullptr, guest_main, &g); }
  void end() {  // the app asks the guest to end, the guest thread ends, then the sink stops
    boundary::request_stop(m);
    g.quit.store(true);
    pthread_join(g.t, nullptr);
    audio::stop();
  }
};

// The DSP's audio frames a second (boundary.h): 32728 / 160.
constexpr double kFramesASecond = double(boundary::kAudioRate) / boundary::kAudioFrameSamples;

// --- the stretcher's cases ------------------------------------------------------------------

constexpr int kTone = 500, kAmp = 10000;
constexpr uint32_t kHighWater = 16;  // msr-linux's --audio-hw
// The largest step of the sine at 48000 Hz, and a little for rounding and the crossfades.
const int kToneStep = int(kAmp * 2 * M_PI * kTone / 48000) * 11 / 10;

int16_t tone(uint64_t n) { return int16_t(lround(kAmp * sin(2 * M_PI * kTone * double(n) / 32728))); }

// Lets the sink make `n` writes and waits until it waits with the next period filled.
void let_write(int n) {
  std::unique_lock<std::mutex> l(g_fake.mu);
  for (int i = 0; i < n; ++i) {
    g_fake.cv.wait(l, [] { return g_fake.waiting && g_fake.allowed == 0; });
    g_fake.allowed = 1, g_fake.waiting = false;
    g_fake.cv.notify_all();
  }
  g_fake.cv.wait(l, [] { return g_fake.waiting && g_fake.allowed == 0; });
}

void pause_stepped() {
  pthread_t t;
  std::atomic<bool> paused{false};
  pthread_create(&t, nullptr, [](void* p) -> void* {
    audio::pause();
    static_cast<std::atomic<bool>*>(p)->store(true);
    return nullptr;
  }, &paused);
  sleep_ms(30);  // let pause() request the fade before releasing the waiting write
  while (!paused.load()) {
    {
      std::lock_guard<std::mutex> l(g_fake.mu);
      if (g_fake.waiting && g_fake.allowed == 0) {
        g_fake.allowed = 1, g_fake.waiting = false;
        g_fake.cv.notify_all();
      }
    }
    sleep_ms(1);
  }
  pthread_join(t, nullptr);
}

void release_stepped() {
  std::lock_guard<std::mutex> l(g_fake.mu);
  g_fake.stepped = false;
  g_fake.cv.notify_all();
}

// The guest and the device in virtual time: every 10 ms the device takes a period of 480 frames;
// before it the guest's frames of one VBlank at `speed` times full speed, each with its audio (a
// 500 Hz sine, ring entries), written while the ring is below its high-water mark (it waits, else).
struct Rig {
  Run r;
  boundary::AudioWriter w;
  double t = 0, guest = 0, owed = kHighWater;  // the ring is full before the first period
  uint64_t n = 0;                              // input samples made
  std::vector<int16_t> out;                    // left channel
  Rig(const char* dir, const char* name, bool stretch) : r(dir, name, kHighWater) {
    fake_reset();
    g_fake.stepped = true;
    audio::set_stretch(stretch);
    write();
    check(audio::open() && audio::start(&r.m), "open() or start() refused");
    let_write(0);
  }
  void write() {
    while (owed >= 1) {
      if (boundary::load(r.m.control->audio_written) - boundary::load(r.m.control->audio_read) >=
          kHighWater)
        break;
      int16_t f[320];
      for (int i = 0; i < 160; ++i, ++n) f[2 * i] = f[2 * i + 1] = tone(n);
      boundary::write_audio(r.m, w, f);
      owed -= 1;
    }
  }
  void run(double seconds, double speed) {
    for (const double end = t + seconds; t < end - 1e-9; t += 0.01) {
      while (speed > 0 && guest <= t) {
        if (owed < 1) owed += 32728.0 / 160 / 59.83;
        write();
        if (owed >= 1) break;  // waiting for the ring
        guest = std::max(guest, t - 0.01) + 1 / (59.83 * speed * (speed >= 1 ? 1.5 : 1));
      }
      if (speed <= 0) guest = t + 0.01;
      let_write(1);
    }
    out = fake_left();
  }
  // The thread is let go and ended.
  void end() {
    release_stepped();
    boundary::request_stop(r.m);
    audio::stop();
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

// The delay over a stretch of a run, ms: what waited at the periods' starts.
double delay_ms(const audio::Counts& a, const audio::Counts& b) {
  return b.ahead_n > a.ahead_n
             ? double(b.ahead_sum - a.ahead_sum) / double(b.ahead_n - a.ahead_n) / 32.728
             : 0;
}
double ratio(const audio::Counts& a, const audio::Counts& b) {
  return b.src_out > a.src_out ? double(int64_t(b.src_in - a.src_in)) / double(b.src_out - a.src_out)
                               : 0;
}

void report(bool ok, const char* text, double v) {
  char what[200];
  snprintf(what, sizeof what, "%s: %g", text, v);
  check(ok, what);
}

void stretch_cases(const char* dir) {
  {
    g_case = "stretch-full";
    Rig r(dir, g_case, true);
    r.run(10, 1);
    resample::Linear rs;
    resample::init(&rs, 32728, 48000);
    std::vector<int16_t> in, want(2 * r.out.size());
    for (uint64_t i = 0; i < r.n; ++i) in.push_back(tone(i)), in.push_back(tone(i));
    size_t used = 0;
    const size_t made = resample::run(&rs, in.data(), r.n, want.data(), r.out.size(), &used);
    size_t differ = 0;
    for (size_t i = 240; i < r.out.size() && i < made; ++i) differ += r.out[i] != want[2 * i];
    report(r.out.size() == 480000 && differ == 0,
           "frames at full speed that are not the resampled input", double(differ));
    const audio::Counts c = audio::counts();
    check(c.jumps == 0 && c.holds == 0 && c.underruns == 0, "the stretcher was not out of the way");
    r.end();
  }
  for (const bool off : {false, true}) {
    g_case = off ? "stretch-off" : "stretch-slow";
    Rig r(dir, g_case, !off);
    r.run(2, 1);
    r.run(2, 0.85);  // settling
    const audio::Counts a = audio::counts();
    r.run(10, 0.85);
    const audio::Counts b = audio::counts();
    const double f = r.pitch(4, 14);
    size_t silent = 0;
    const int gaps = r.gaps(4, &silent);
    printf("%s: %d gaps, %zu frames of silence, %.2f Hz, ratio %.3f, delay %.1f ms, step %d\n",
           g_case, gaps, silent, f, ratio(a, b), delay_ms(a, b), r.step(4));
    if (off) {
      check(gaps > 100 && b.jumps == 0, "with the stretcher off a slow guest has no gaps");
    } else {
      report(gaps == 0, "gaps at 0.85 of full speed", gaps);
      report(fabs(f - kTone) < 2.5, "the tone's frequency", f);
      report(fabs(ratio(a, b) - 0.85) < 0.02, "the ratio", ratio(a, b));
      report(delay_ms(a, b) < 100, "the delay, ms", delay_ms(a, b));
      report(r.step(4) <= kToneStep, "a step at a join", r.step(4));
    }
    r.end();
  }
  {
    g_case = "stretch-recover";
    Rig r(dir, g_case, true);
    r.run(3, 1);
    const audio::Counts a = audio::counts();
    r.run(2, 1);
    const audio::Counts b = audio::counts();
    r.run(10, 0.8);
    r.run(5, 1);
    const audio::Counts c = audio::counts();
    r.run(5, 1);
    const audio::Counts d = audio::counts();
    printf("%s: delay %.1f ms before, %.1f ms after; ratio after %.4f; step %d\n", g_case,
           delay_ms(a, b), delay_ms(c, d), ratio(c, d), r.step(1));
    report(delay_ms(c, d) < delay_ms(a, b) + 17, "the delay did not go back", delay_ms(c, d));
    report(ratio(c, d) > 0.999 && ratio(c, d) < 1.001, "the ratio after", ratio(c, d));
    check(d.jumps == c.jumps, "jumps at full speed after the slow stretch");
    report(r.step(1) <= kToneStep, "a step", r.step(1));
    r.end();
  }
  {
    g_case = "stretch-stop";
    Rig r(dir, g_case, true);
    r.run(2, 1);
    r.run(1, 0);  // a room is loaded
    r.run(3, 1);
    size_t silent = 0;
    const int gaps = r.gaps(1, &silent);
    printf("%s: %d gaps, %.0f ms of silence, step %d\n", g_case, gaps, double(silent) / 48,
           r.step(1));
    report(gaps == 1, "a stop is not one fade-out and one fade-in", gaps);
    report(silent > 40000 && silent < 52000, "the silence of a 1 s stop, frames", double(silent));
    report(r.step(1) <= kToneStep, "a step", r.step(1));
    r.end();
  }
  {
    // Below the limit: silence with fades, no run of short gaps, and back when the guest is.
    g_case = "stretch-limit";
    Rig r(dir, g_case, true);
    r.run(2, 1);
    r.run(10, 0.35);
    const int slow = r.gaps(4);
    r.run(3, 1);
    size_t silent = 0;
    r.gaps(14, &silent);
    printf("%s: %d gaps in 8 s at 0.35, step %d\n", g_case, slow, r.step(1));
    report(slow <= 24, "gaps below the limit", slow);
    check(silent == 0, "the sound did not come back at full speed");
    report(r.step(1) <= kToneStep, "a step", r.step(1));
    r.end();
  }
  {
    g_case = "stretch-resume";
    Rig r(dir, g_case, true);
    r.run(2, 1);
    r.run(5, 0.85);
    {
      std::lock_guard<std::mutex> l(g_fake.mu);
      g_fake.epipe = 1;
    }
    let_write(4);  // the recovered device's empty buffer, filled at once
    r.run(3, 0.85);
    check(audio::counts().xruns == 1, "the device's underrun not counted");
    size_t silent = 0;
    report(r.gaps(2, &silent) == 0, "gaps after the device's underrun", double(silent));
    report(r.step(1) <= kToneStep, "a step around the device's underrun", r.step(1));
    pause_stepped();
    const size_t at_pause = fake_left().size();
    r.owed = kHighWater;  // nothing read while paused: the guest has filled the ring and waits
    r.write();
    audio::resume();
    let_write(4);
    r.run(3, 0.85);
    r.gaps(double(at_pause) / 48000, &silent);
    printf("%s: %zu frames of silence after the pause, step %d\n", g_case, silent, r.step(1));
    check(logged("AUDIO the sound faded out in") && r.out[at_pause - 1] == 0,
          "no fade-out to silence at the pause");
    report(silent == 0, "silence after the resume, frames", double(silent));
    report(r.step(1) <= kToneStep, "a step around the pause", r.step(1));
    r.end();
  }
  audio::set_stretch(true);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: t_linux_audio <scratch dir>\n");
    return 2;
  }
  const char* dir = argv[1];
  const pcm::Ops ops = {nullptr, f_open, f_write, f_recover, f_drop, f_prepare, f_close, f_text};

  g_case = "unconfigured";
  check(!audio::open() && logged("AUDIO FAIL no output device configured"),
        "open() without a device is refused by name");
  audio::configure(ops, "fake-pcm");

  g_case = "open-fails";
  fake_reset();
  g_fake.open_result = -ENOENT;
  check(!audio::open() && logged("AUDIO FAIL the device fake-pcm: snd_pcm_open: no such device fake-pcm"),
        "a device that does not open is named");
  {
    Run r(dir, "open-fails");
    check(!audio::start(&r.m), "start() without a stream refused");
  }
  audio::stop();

  g_case = "bad-params";
  fake_reset();
  g_fake.give.rate = 48000, g_fake.give.period = 960, g_fake.give.buffer = 480;
  check(!audio::open() && logged("needs a rate of 1-1000000 Hz and a buffer of at least one period"),
        "a buffer below its period refused by name");
  check(g_fake.closes == 1, "the refused device closed");

  g_case = "pace";
  {
    fake_reset();
    Run r(dir, "pace");
    check(audio::open() && logged("AUDIO stream: ALSA fake-pcm, 48000 Hz, S16_LE, 2 channels, period 480 "
                                  "frames (writes of 480), buffer 1920 frames (40.0 ms)"),
          "the stream opened with the sink's period and buffer, logged");
    check(audio::start(&r.m) && logged("AUDIO started: the sink's thread runs"), "start()");
    r.guest_start();
    sleep_ms(300);
    const uint32_t w0 = r.g.written.load();
    // The first period after the guest's start may find its first frames alone in the ring (the
    // guest thread just started): counted from here.
    const audio::Counts c0 = audio::counts();
    const uint64_t t0 = now_ns();
    sleep_ms(1000);
    const double rate = double(r.g.written.load() - w0) * 1e9 / double(now_ns() - t0);
    char what[200];
    snprintf(what, sizeof what, "the guest wrote %.1f audio frames a second, not the DSP's %.2f +-10 %%",
             rate, kFramesASecond);
    check(rate > kFramesASecond * 0.9 && rate < kFramesASecond * 1.1, what);
    const audio::Counts c = audio::counts();
    check(c.read > 150 && c.underruns == c0.underruns && c.silent == c0.silent && c.xruns == 0 &&
              !c.bad,
          "the sink read the ring with no underrun once the guest runs");
    check(c.rate == 48000 && c.min_frames == 480 && c.max_frames == 480 && c.callbacks > 100,
          "the counts name the rate and the periods written");
    const std::vector<int16_t> out = fake_left();
    size_t first = 0;
    while (first < out.size() && out[first] == 0) ++first;
    check(first < out.size() && out[first] < kNoClick, "the sound starts with a fade-in");
    check(largest_step(out) <= kNoClick, "no step in the sound");
    check(out.size() > 2000 && out[out.size() - 1] == kLevel && out[out.size() - 500] == kLevel,
          "the sound is the guest's level");
    r.end();
    const int writes = fake_writes();
    sleep_ms(50);
    check(fake_writes() == writes && g_fake.closes == 1 && !g_fake.open,
          "stop() ended the thread and closed the device");
  }

  g_case = "underrun";
  {
    fake_reset();
    Run r(dir, "underrun");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    r.guest_start();
    sleep_ms(100);
    const uint32_t u0 = audio::counts().underruns;
    sleep_ms(200);
    check(audio::counts().underruns == u0, "no underrun while the guest writes");
    r.g.writing.store(false);
    sleep_ms(200);
    const audio::Counts c = audio::counts();
    check(c.underruns > 10 && c.silent > 5000, "the ring's running dry counted as underruns and silence");
    r.g.writing.store(true);
    sleep_ms(200);
    const std::vector<int16_t> out = fake_left();
    check(largest_step(out) <= kNoClick, "ramped down at the underrun and faded in after it");
    check(out[out.size() - 1] == kLevel, "the sound comes back");
    r.end();
  }

  g_case = "xrun";
  {
    fake_reset();
    Run r(dir, "xrun");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    r.guest_start();
    sleep_ms(150);
    g_fake.mu.lock();
    g_fake.epipe = 1;
    g_fake.mu.unlock();
    sleep_ms(150);
    const uint32_t read0 = audio::counts().read;
    sleep_ms(150);
    const audio::Counts c = audio::counts();
    check(c.xruns == 1 && g_fake.recovers == 1, "the device's underrun recovered and counted");
    check(c.read > read0 + 20, "the sound goes on after it");
    r.end();
  }

  g_case = "dead";
  {
    fake_reset();
    Run r(dir, "dead");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    r.guest_start();
    sleep_ms(150);
    g_fake.mu.lock();
    g_fake.broken = true, g_fake.recover_result = -ENODEV;
    g_fake.mu.unlock();
    sleep_ms(200);
    check(logged("AUDIO FAIL the device's write: Input/output error, and it could not be recovered"),
          "the lost device named");
    const uint32_t w0 = r.g.written.load();
    const audio::Counts c0 = audio::counts();
    const uint64_t t0 = now_ns();
    sleep_ms(500);
    const double rate = double(r.g.written.load() - w0) * 1e9 / double(now_ns() - t0);
    const audio::Counts c = audio::counts();
    check(rate > kFramesASecond * 0.85 && rate < kFramesASecond * 1.15,
          "the guest stays paced in real time without the device");
    check(c.underruns - c0.underruns > 30 && c.silent - c0.silent > 20000,
          "every period counted as silence");
    check(g_fake.recovers == 1, "one recovery tried, then no more writes to the device");
    r.end();
  }

  g_case = "pause";
  {
    fake_reset();
    Run r(dir, "pause");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    r.guest_start();
    sleep_ms(200);
    const uint64_t t0 = now_ns();
    audio::pause();
    check(now_ns() - t0 < 200000000ull && logged("AUDIO the sound faded out in") &&
              !logged("the wait's cap"),
          "pause() returns once the fade-out has been played");
    check(g_fake.drops == 1 && logged("AUDIO paused: the stream dropped (ok)"), "the stream dropped once");
    const uint32_t read0 = audio::counts().read;
    const int writes0 = fake_writes();
    sleep_ms(150);
    check(audio::counts().read == read0 && fake_writes() == writes0,
          "nothing read from the ring or written while paused");
    const std::vector<int16_t> before = fake_left();
    check(largest_step(before) <= kNoClick && before[before.size() - 1] == 0,
          "the sound faded out to silence");
    audio::resume();
    sleep_ms(200);
    check(g_fake.prepares == 1 && audio::counts().read > read0 + 20, "resume() prepares and plays");
    const std::vector<int16_t> after = fake_left();
    check(largest_step(after) <= kNoClick && after[after.size() - 1] == kLevel,
          "faded in after the resume");
    r.end();
    check(g_fake.closes == 1, "closed");
  }

  // Three DSP entries cover the first period and part of the fade. No new
  // entries arrive before the first period after resume().
  g_case = "empty-resume";
  {
    fake_reset();
    g_fake.stepped = true;
    Run r(dir, g_case);
    int16_t block[boundary::kAudioFrameSamples * 2];
    for (auto& sample : block) sample = kLevel;
    boundary::AudioWriter w;
    for (int i = 0; i < 3; ++i)
      check(boundary::write_audio(r.m, w, block) == boundary::Audio::kWritten, "ring write");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    let_write(0);
    pause_stepped();
    const auto start = fake_left();
    check(start.size() >= 480 && start[479] == kLevel && start.back() == 0,
          "expected the stream to fade out from the starting level");
    audio::resume();
    let_write(1);
    const auto out = fake_left();
    check(out.size() > start.size() &&
              std::all_of(out.begin() + start.size(), out.end(), [](int16_t v) { return v == 0; }),
          "an empty stream replayed the pre-pause level");
    release_stepped();
    boundary::request_stop(r.m);
    audio::stop();
  }

  g_case = "startup";
  {
    fake_reset();
    Run r(dir, "startup");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    sleep_ms(150);  // the guest runs but has written nothing yet: the ring is empty
    check(audio::counts().read == 0 && audio::counts().underruns == 0 && audio::counts().silent == 0,
          "no underrun before the first frame read");
    r.guest_start();
    sleep_ms(200);
    check(audio::counts().read > 20, "the ring read once the guest writes");
    boundary::store(r.m.control->run_state, boundary::kStopped);  // the guest has ended
    r.g.writing.store(false);
    sleep_ms(50);
    const audio::Counts c0 = audio::counts();
    sleep_ms(200);
    const audio::Counts c = audio::counts();
    check(c.underruns == c0.underruns && c.silent == c0.silent,
          "no underrun once the guest no longer runs");
    r.end();
  }

  g_case = "rate-32000";
  {
    fake_reset();
    g_fake.give.rate = 32000, g_fake.give.period = 320, g_fake.give.buffer = 1280;
    Run r(dir, "rate-32000");
    check(audio::open() && logged("AUDIO stream: ALSA fake-pcm, 32000 Hz") && audio::start(&r.m),
          "open() at 32000 Hz, logged, and start()");
    r.guest_start();
    sleep_ms(300);
    const uint32_t w0 = r.g.written.load();
    const uint64_t t0 = now_ns();
    sleep_ms(1000);
    const double rate = double(r.g.written.load() - w0) * 1e9 / double(now_ns() - t0);
    char what[200];
    snprintf(what, sizeof what, "at 32000 Hz the guest wrote %.1f audio frames a second, not %.2f +-10 %%",
             rate, kFramesASecond);
    check(rate > kFramesASecond * 0.9 && rate < kFramesASecond * 1.1, what);
    r.end();
  }

  g_case = "period-buffer";
  {
    fake_reset();
    g_fake.give.rate = 48000, g_fake.give.period = 480, g_fake.give.buffer = 480;
    check(audio::open(), "a buffer of exactly one period opens");
    audio::stop();
  }

  g_case = "big-period";
  {
    fake_reset();
    g_fake.give.rate = 48000, g_fake.give.period = 8192, g_fake.give.buffer = 16384;
    Run r(dir, "big-period");
    check(audio::open() && logged("period 8192 frames (writes of 1024)") && audio::start(&r.m),
          "open() with a period above the largest write, logged, and start()");
    r.guest_start();
    sleep_ms(300);
    check(g_fake.max_write == 1024, "no write of more than 1024 frames");
    check(audio::counts().read > 20, "the ring read");
    r.end();
    // At 16000 Hz, 800 ring samples are 391 frames.
    fake_reset();
    g_fake.give.rate = 16000, g_fake.give.period = 8192, g_fake.give.buffer = 16384;
    check(audio::open() && logged("period 8192 frames (writes of 391)"),
          "writes capped by the ring samples they take");
    audio::stop();
    fake_reset();
    g_fake.give.rate = 40, g_fake.give.period = 480, g_fake.give.buffer = 1920;
    check(!audio::open() && logged("at 40 Hz: one frame takes more than 800 ring samples") && g_fake.closes == 1,
          "a rate at which one frame takes too many ring samples refused by name");
  }

  g_case = "pause-played";
  {
    fake_reset();
    Run r(dir, "pause-played");
    check(audio::open() && audio::start(&r.m), "open() and start()");
    r.guest_start();
    sleep_ms(200);
    audio::pause();
    const std::vector<int16_t> out = fake_left();
    size_t played;
    {
      std::lock_guard<std::mutex> l(g_fake.mu);
      played = g_fake.played_at_drop;
    }
    check(g_fake.drops == 1 && played > 0 && played <= out.size(), "dropped once, after some sound");
    // Everything before the drop that was heard: it ends in silence, and no step on its way there.
    size_t loud = 0;
    for (size_t i = 0; i < played && i < out.size(); ++i)
      if (out[i] != 0) loud = i + 1;
    char what[200];
    snprintf(what, sizeof what, "the fade-out played before the drop (%zu frames played, the last "
             "non-silent at %zu, level there %d)", played, loud, loud > 0 ? int(out[loud - 1]) : 0);
    check(loud > 0 && loud + 100 < played && out[loud - 1] < kNoClick, what);
    audio::resume();
    r.end();
  }

  stretch_cases(dir);

  if (g_fail == 0) printf("PASS linux_audio\n");
  return g_fail == 0 ? 0 : 1;
}
