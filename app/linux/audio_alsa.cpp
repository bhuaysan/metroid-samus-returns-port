// msr-linux's audio sink (audio.h, audio_linux.h): a thread of its own reads the boundary's audio
// ring, resamples it from 32728 Hz to the device's rate (resample.h) and writes it to an ALSA
// playback PCM (pcm.h) one period at a time (at most kMaxChunk). Between the ring and the
// resampler sits the time stretcher (stretch.h), as in audio.cpp: a guest below full speed is
// played slower at the same pitch, one at full speed is copied as it is, and --stretch 0
// (set_stretch) leaves it out. The blocking write waits while the device's buffer
// is full, so the thread reads the ring as fast as the device plays it; that real-time pace is
// what paces the guest, as the AAudio callback does on Android (app/jni/audio.cpp).
//
// What a period holds matches an AAudio callback (audio.cpp's fill()): the ring's frames
// resampled; when the sound runs short while the guest runs, its end is ramped down (with the
// stretcher, past the last sample if it has to) and followed by silence, counted as an underrun and its frames as silence; a 5 ms fade-in at
// every start and after every short period; on pause() a 5 ms fade-out, then silence until a
// whole buffer of it is written (the ramp has been played), then the stream is dropped (its
// silence discarded) and the thread waits for resume(), which prepares it and fades in. The
// device's own underruns (-EPIPE) are recovered (snd_pcm_recover) and counted as xruns. A write
// the device cannot recover from ends the sound but not the pacing: the thread keeps reading the
// ring at the device's rate by the clock, and counts every period as an underrun of silence.
//
// Device: "default" unless --audio-device names another (cli.h); kRate 48000 is the sample rate
// the sink asks for.
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "app_log.h"
#include "audio.h"
#include "audio_linux.h"
#include "cbtime.h"
#include "resample.h"
#include "stretch.h"

namespace audio {
namespace {

constexpr uint32_t kFrame = boundary::kAudioFrameSamples;
static_assert(kFrame == stretch::kFrame && boundary::kAudioRate == stretch::kRate);
// The most one write takes, in frames of the device and in ring samples (32728 Hz): a write
// takes at most kMaxChunk frames and at most kMaxNeed samples, whatever the period. The
// stretcher's margins are counted past one write's samples, so kMaxNeed keeps its target within
// what it takes ahead, and what it keeps while held within its store.
constexpr unsigned long kMaxChunk = 1024;
constexpr uint32_t kMaxNeed = 800;
static_assert(kMaxNeed + stretch::kTargetMargin <= stretch::kAheadCap);
static_assert(kMaxNeed + stretch::kStartMargin + stretch::kFrame + stretch::kLagMax +
                  stretch::kOverlap <= stretch::kCapacity);
constexpr uint32_t kFadeMs = 5;            // audio.cpp's ramp
constexpr int kFadeWaitMs = 250;           // pause() waits at most this long for the fade-out
// ASSUMPTION: SCHED_FIFO priority 10 lets the sink's thread wake for each period ahead of the
// render thread and the guest (SCHED_OTHER) as AAudio's high-priority callback does on Android;
// the kernel's real-time throttling bounds it if it ever spins; flips if a run as root logs the
// FIFO refused (the thread then runs at the default policy and says so).
constexpr int kFifoPriority = 10;

uint64_t now_ns() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

pcm::Ops g_ops = {};
bool g_configured = false;
const char* g_name = "default";
unsigned long g_want_buffer = kBuffer;  // configure()'s
pcm::Params g_got;        // the open stream's
unsigned long g_chunk = 0;  // frames a write: the period, capped (kMaxChunk, kMaxNeed)
bool g_open = false;      // under g_mu: the device is open

// The thread and its requests. Under g_mu: g_running, g_quit, g_pause_req, g_paused_ack.
std::mutex g_mu;
std::condition_variable g_cv;
pthread_t g_thread;
bool g_running = false, g_quit = false, g_pause_req = false, g_paused_ack = false;
std::atomic<boundary::Map*> g_map{nullptr};

// The thread's own state (only it touches these while it runs).
resample::Linear g_rs;
int16_t g_pending[stretch::kChunk * 2];  // the ring frame (or stretched chunk) being resampled
uint32_t g_pos = 0, g_count = 0;          // its frames consumed, its frames
stretch::Stretcher g_st;
int16_t g_last[2] = {0, 0};  // the last frame of the last period
std::atomic<bool> g_stretch{true};  // set_stretch()
int16_t g_out[kMaxChunk * 2];
uint32_t g_ramp_frames = 240, g_ramp_in = 0, g_ramp_out = 0;
uint64_t g_ramp_tail = 0;
bool g_dead = false;      // a write the device could not recover from: no more sound this run
bool g_fade_in = true;
bool g_faded = false;     // the fade-out's ramp and a buffer of silence have been written

std::atomic<uint32_t> c_read{0}, c_underruns{0}, c_callbacks{0};
std::atomic<uint64_t> c_silent{0}, c_first{0}, c_last{0};
std::atomic<int32_t> c_xruns{0}, c_min{0}, c_max{0}, c_rate{0};
std::atomic<bool> c_bad{false};
// The stretcher's measure (audio.h, Counts).
std::atomic<uint64_t> c_src_in{0}, c_src_out{0}, c_ahead_sum{0};
std::atomic<uint32_t> c_ahead_n{0}, c_jumps{0}, c_holds{0};
cbtime::Histogram g_times;

template <typename Gain>
void ramp(int16_t* out, size_t from, size_t to, uint32_t n, Gain gain) {
  for (size_t i = from; i < to; ++i) {
    const int32_t g = int32_t(gain(i));
    out[i * 2] = int16_t(int32_t(out[i * 2]) * g / int32_t(n));
    out[i * 2 + 1] = int16_t(int32_t(out[i * 2 + 1]) * g / int32_t(n));
  }
}

bool guest_runs(boundary::Map* m) {
  return m != nullptr && c_read.load(std::memory_order_relaxed) > 0 &&
         boundary::load(m->control->run_state) == boundary::kRunning &&
         boundary::load(m->control->app_request) == boundary::kRun;
}

// One period of `want` frames into g_out (audio.cpp's fill(), header above). `fading`: pause()
// asked for the fade-out.
void fill(size_t want, bool fading) {
  int16_t* out = g_out;
  size_t done = 0;
  boundary::Map* m = g_map.load(std::memory_order_acquire);
  const uint32_t calls = c_callbacks.fetch_add(1, std::memory_order_relaxed);
  if (calls == 0) c_min.store(int32_t(want), std::memory_order_relaxed);
  c_max.store(std::max<int32_t>(c_max.load(std::memory_order_relaxed), int32_t(want)),
              std::memory_order_relaxed);
  if (g_fade_in) {
    g_fade_in = false, g_ramp_in = 0, g_ramp_out = 0, g_ramp_tail = 0;
    // An empty first buffer must not ramp down from the pre-pause level.
    g_last[0] = g_last[1] = 0;
  }
  const uint32_t n = g_ramp_frames;
  const size_t limit = !fading ? want : g_ramp_out >= n ? 0 : std::min<size_t>(want, n - g_ramp_out);
  // One ring entry into `f`; false when there is none (or the ring is broken).
  const auto pull = [m](int16_t* f) {
    if (m == nullptr || c_bad.load(std::memory_order_relaxed)) return false;
    bool bad = false;
    if (boundary::read_audio(*m, f, 1, &bad) != 1) {
      if (bad) c_bad.store(true, std::memory_order_relaxed);
      return false;
    }
    const uint64_t t = now_ns();
    if (c_read.fetch_add(1, std::memory_order_relaxed) == 0) c_first.store(t, std::memory_order_relaxed);
    c_last.store(t, std::memory_order_relaxed);
    return true;
  };
  const bool stretching = g_stretch.load(std::memory_order_relaxed);
  bool held = false;
  if (!fading && m != nullptr && c_read.load(std::memory_order_relaxed) > 0) {
    const uint32_t written = boundary::load(m->control->audio_written);
    const uint32_t unread = written - boundary::load(m->control->audio_read);
    const uint32_t ring = unread <= boundary::kAudioRingFrames ? unread * kFrame : 0;
    const uint32_t left = g_count - g_pos;
    c_ahead_sum.fetch_add(ring + left + g_st.ahead(), std::memory_order_relaxed);
    c_ahead_n.fetch_add(1, std::memory_order_relaxed);
    if (stretching && guest_runs(m)) {
      const uint32_t need = uint32_t((uint64_t(want) * boundary::kAudioRate + g_rs.out_rate - 1) /
                                     g_rs.out_rate);
      held = !g_st.steer(ring + left, need, written * kFrame);
      g_st.take_ahead(pull, std::min(unread, boundary::kAudioRingFrames));
    }
  }
  while (done < limit && !held && m != nullptr && !c_bad.load(std::memory_order_relaxed)) {
    if (g_pos == g_count) {  // the resampler took every frame it was given: the next ones
      uint32_t got = 0;
      if (stretching) got = g_st.next(g_pending, pull, !fading);
      else if (pull(g_pending)) got = kFrame;
      if (got == 0) break;
      c_src_out.fetch_add(got, std::memory_order_relaxed);
      g_pos = 0, g_count = got;
    }
    size_t used = 0;
    done += resample::run(&g_rs, g_pending + g_pos * 2, g_count - g_pos, out + done * 2,
                          limit - done, &used);
    g_pos += uint32_t(used);
  }
  // With the stretcher off every sample given to the resampler is one passed.
  if (!stretching) c_src_in.store(c_src_out.load(std::memory_order_relaxed), std::memory_order_relaxed);
  else {
    c_src_in.store(g_st.position(), std::memory_order_relaxed);
    c_jumps.store(g_st.jumps(), std::memory_order_relaxed);
    c_holds.store(g_st.holds(), std::memory_order_relaxed);
  }
  if (g_dead) {  // nothing reaches the device: all of it is silence
    if (guest_runs(m)) {
      c_underruns.fetch_add(1, std::memory_order_relaxed);
      c_silent.fetch_add(want, std::memory_order_relaxed);
    }
    return;
  }
  if (g_ramp_in < n) {
    const size_t to = std::min<size_t>(done, n - g_ramp_in);
    const uint32_t at = g_ramp_in;
    ramp(out, 0, to, n, [at](size_t i) { return at + i; });
    g_ramp_in += uint32_t(to);
  }
  if (fading) {
    const uint32_t at = g_ramp_out;
    ramp(out, 0, done, n, [at, n](size_t i) { return n - (at + i); });
    g_ramp_out = done < limit ? n : g_ramp_out + uint32_t(done);
    memset(out + done * 2, 0, (want - done) * 2 * sizeof(int16_t));
    if (g_ramp_out >= n) g_ramp_tail += want - done;
    if (g_ramp_out >= n && g_ramp_tail >= g_got.buffer) g_faded = true;
    return;  // the fade's silence is no underrun
  }
  if (done < want) {
    const size_t k = std::min<size_t>(done, n);
    memset(out + done * 2, 0, (want - done) * 2 * sizeof(int16_t));
    if (stretching && k < n) {
      // Less than a ramp of sound is left (the stretcher plays to the last sample): the ramp
      // goes on from the last frame written, after the sound.
      const int16_t last[2] = {done > 0 ? out[done * 2 - 2] : g_last[0],
                               done > 0 ? out[done * 2 - 1] : g_last[1]};
      const size_t tail = std::min<size_t>(n, want - done);
      for (size_t i = 0; i < tail; ++i)
        for (int c = 0; c < 2; ++c)
          out[(done + i) * 2 + c] = int16_t(int32_t(last[c]) * int32_t(tail - 1 - i) / int32_t(tail));
    } else {
      ramp(out, done - k, done, uint32_t(k), [done](size_t i) { return done - i - 1; });
    }
    g_ramp_in = 0;
    if (guest_runs(m)) {
      if (stretching) g_st.ran_out();
      c_underruns.fetch_add(1, std::memory_order_relaxed);
      c_silent.fetch_add(want - done, std::memory_order_relaxed);
    }
  }
  if (want > 0) g_last[0] = out[want * 2 - 2], g_last[1] = out[want * 2 - 1];
}

// Writes g_out's `frames` to the device; the device's underruns are recovered and counted. One it
// cannot recover from sets g_dead (logged once).
void write_all(unsigned long frames) {
  unsigned long at = 0;
  while (at < frames && !g_dead) {
    const long r = g_ops.write(g_ops.ctx, g_out + at * 2, frames - at);
    if (r > 0) {
      at += static_cast<unsigned long>(r);
      continue;
    }
    if (r == 0 || r == -EAGAIN || r == -EINTR) {  // nothing taken: wait a little and try again
      const struct timespec t = {0, 1000000};
      nanosleep(&t, nullptr);
      continue;
    }
    if (r == -EPIPE) c_xruns.fetch_add(1, std::memory_order_relaxed);
    const int rc = g_ops.recover(g_ops.ctx, int(r));
    if (rc < 0) {
      LOG("AUDIO FAIL the device's write: %s, and it could not be recovered: %s; no sound from "
          "here on (the ring is still read at the device's rate, every period counted silent)",
          g_ops.text(int(r)), g_ops.text(rc));
      g_dead = true;
    }
  }
}

// A period's time at the device's rate, for the clock when the device is gone.
void sleep_period(unsigned long frames, uint64_t* next) {
  const uint64_t ns = uint64_t(frames) * 1000000000ull / (g_got.rate > 0 ? g_got.rate : kRate);
  *next = *next == 0 ? now_ns() + ns : *next + ns;
  struct timespec t = {time_t(*next / 1000000000ull), long(*next % 1000000000ull)};
  clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr);
}

void* thread_main(void*) {
  uint64_t next = 0;  // the clock's next period end, when the device is gone
  for (;;) {
    bool fading;
    {
      std::unique_lock<std::mutex> l(g_mu);
      if (g_quit) break;
      if (g_pause_req && (g_faded || g_dead)) {
        if (!g_dead) {
          const int r = g_ops.drop(g_ops.ctx);
          LOG("AUDIO paused: the stream dropped (%s)", r < 0 ? g_ops.text(r) : "ok");
        }
        g_paused_ack = true;
        g_cv.notify_all();
        g_cv.wait(l, [] { return !g_pause_req || g_quit; });
        g_paused_ack = false;
        if (g_quit) break;
        if (!g_dead) {
          const int r = g_ops.prepare(g_ops.ctx);
          LOG("AUDIO resumed: the stream prepared (%s)", r < 0 ? g_ops.text(r) : "ok");
        }
        g_fade_in = true, g_faded = false, next = 0;
      }
      fading = g_pause_req;
    }
    const uint64_t t0 = now_ns();
    fill(g_chunk, fading);
    g_times.add(now_ns() - t0);
    if (g_dead) sleep_period(g_chunk, &next);
    else write_all(g_chunk);
  }
  return nullptr;
}

}  // namespace

void configure(const pcm::Ops& ops, const char* name, unsigned long buffer) {
  std::lock_guard<std::mutex> l(g_mu);
  g_ops = ops, g_name = name, g_configured = true;
  g_want_buffer = buffer != 0 ? buffer : kBuffer;
}

bool open() {
  std::lock_guard<std::mutex> l(g_mu);
  for (std::atomic<uint32_t>* c : {&c_read, &c_underruns, &c_callbacks}) c->store(0);
  for (std::atomic<uint64_t>* c : {&c_silent, &c_first, &c_last}) c->store(0);
  for (std::atomic<int32_t>* c : {&c_xruns, &c_min, &c_max, &c_rate}) c->store(0);
  c_bad.store(false);
  for (std::atomic<uint64_t>* c : {&c_src_in, &c_src_out, &c_ahead_sum}) c->store(0);
  for (std::atomic<uint32_t>* c : {&c_ahead_n, &c_jumps, &c_holds}) c->store(0);
  if (!g_configured) {
    LOG("AUDIO FAIL no output device configured (audio::configure)");
    return false;
  }
  if (g_open || g_running) {
    LOG("AUDIO FAIL open(): the last run's stream is still open");
    return false;
  }
  char err[256] = "";
  pcm::Params want;
  want.rate = kRate, want.period = kPeriod, want.buffer = g_want_buffer;
  pcm::Params got;
  const int r = g_ops.open(g_ops.ctx, g_name, want, &got, err, sizeof err);
  if (r < 0) {
    LOG("AUDIO FAIL the device %s: %s", g_name, err);
    return false;
  }
  if (got.period == 0 || got.buffer < got.period ||
      !resample::init(&g_rs, boundary::kAudioRate, got.rate)) {
    LOG("AUDIO FAIL the device %s opened at %u Hz, period %lu, buffer %lu frames: the sink needs "
        "a rate of 1-1000000 Hz and a buffer of at least one period", g_name, got.rate,
        got.period, got.buffer);
    g_ops.close(g_ops.ctx);
    return false;
  }
  // Frames of the device that take at most kMaxNeed samples.
  const unsigned long most = static_cast<unsigned long>(uint64_t(kMaxNeed) * got.rate /
                                                        boundary::kAudioRate);
  if (most == 0) {
    LOG("AUDIO FAIL the device %s opened at %u Hz: one frame takes more than %u ring samples",
        g_name, got.rate, kMaxNeed);
    g_ops.close(g_ops.ctx);
    return false;
  }
  g_got = got;
  g_chunk = std::min({got.period, kMaxChunk, most});
  g_pos = g_count = 0;
  g_st.reset();
  g_last[0] = g_last[1] = 0;
  g_ramp_frames = got.rate * kFadeMs / 1000;
  g_fade_in = true, g_faded = false, g_dead = false;
  g_quit = g_pause_req = g_paused_ack = false;
  c_rate.store(int32_t(got.rate));
  g_open = true;
  LOG("AUDIO stream: ALSA %s, %u Hz, S16_LE, 2 channels, period %lu frames (writes of %lu), "
      "buffer %lu frames (%.1f ms); resampling %u -> %u Hz, linear",
      g_name, got.rate, got.period, g_chunk, got.buffer,
      double(got.buffer) * 1000.0 / double(got.rate), boundary::kAudioRate, got.rate);
  return true;
}

bool start(boundary::Map* m) {
  std::lock_guard<std::mutex> l(g_mu);
  if (!g_open || g_running) return false;
  g_map.store(m, std::memory_order_release);
  pthread_attr_t at;
  pthread_attr_init(&at);
  sched_param sp = {};
  sp.sched_priority = kFifoPriority;
  pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
  pthread_attr_setschedpolicy(&at, SCHED_FIFO);
  pthread_attr_setschedparam(&at, &sp);
  int r = pthread_create(&g_thread, &at, thread_main, nullptr);
  pthread_attr_destroy(&at);
  const bool fifo = r == 0;
  if (r != 0) r = pthread_create(&g_thread, nullptr, thread_main, nullptr);
  if (r != 0) {
    LOG("AUDIO FAIL the sink's thread: %s", strerror(r));
    g_map.store(nullptr, std::memory_order_release);
    return false;
  }
  pthread_setname_np(g_thread, "msr-audio");
  g_running = true;
  LOG("AUDIO started: the sink's thread runs %s", fifo ? "SCHED_FIFO 10" : "at the default "
      "policy (SCHED_FIFO refused)");
  return true;
}

void pause() {
  std::unique_lock<std::mutex> l(g_mu);
  if (!g_running || g_pause_req) return;
  g_pause_req = true;
  const uint64_t t0 = now_ns();
  const bool done = g_cv.wait_for(l, std::chrono::milliseconds(kFadeWaitMs), [] { return g_paused_ack; });
  LOG("AUDIO the sound faded out in %.0f ms%s", double(now_ns() - t0) / 1e6,
      done ? "" : " (the wait's cap: the thread has not paused yet)");
}

void resume() {
  std::lock_guard<std::mutex> l(g_mu);
  if (!g_pause_req) return;
  g_pause_req = false;
  g_cv.notify_all();
}

// ASSUMPTION: a blocking write on the device returns within a period while the stream runs, so the
// join below waits at most that long; flips if a device stops consuming without an error (then
// stop() would wait with it).
void stop() {
  bool join;
  {
    std::lock_guard<std::mutex> l(g_mu);
    join = g_running;
    g_quit = true;
    g_cv.notify_all();
  }
  if (join) pthread_join(g_thread, nullptr);
  std::lock_guard<std::mutex> l(g_mu);
  if (g_open) g_ops.close(g_ops.ctx);
  g_open = g_running = false;
  g_map.store(nullptr, std::memory_order_release);
}

Counts counts() {
  Counts c;
  c.read = c_read.load(std::memory_order_relaxed);
  c.underruns = c_underruns.load(std::memory_order_relaxed);
  c.silent = c_silent.load(std::memory_order_relaxed);
  c.first_ns = c_first.load(std::memory_order_relaxed);
  c.last_ns = c_last.load(std::memory_order_relaxed);
  c.callbacks = c_callbacks.load(std::memory_order_relaxed);
  c.min_frames = c_min.load(std::memory_order_relaxed);
  c.max_frames = c_max.load(std::memory_order_relaxed);
  c.xruns = c_xruns.load(std::memory_order_relaxed);
  // Nothing reopens: a route change while the stream is open is not followed until the next run.
  c.reopened = 0;
  c.rate = c_rate.load(std::memory_order_relaxed);
  c.bad = c_bad.load(std::memory_order_relaxed);
  c.src_in = c_src_in.load(std::memory_order_relaxed);
  c.src_out = c_src_out.load(std::memory_order_relaxed);
  c.ahead_sum = c_ahead_sum.load(std::memory_order_relaxed);
  c.ahead_n = c_ahead_n.load(std::memory_order_relaxed);
  c.jumps = c_jumps.load(std::memory_order_relaxed);
  c.holds = c_holds.load(std::memory_order_relaxed);
  return c;
}

void set_stretch(bool on) { g_stretch.store(on); }

void callback_times(uint32_t* out) { g_times.copy(out); }
uint32_t callback_max_take() { return g_times.take_max(); }

}  // namespace audio
