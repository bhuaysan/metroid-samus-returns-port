// The boundary's audio ring (runtime/shared/boundary.h, "Audio"), with the guest's writer and a
// fake consumer (the app's side) in two host processes:
//   t_audio <dir>
//     layout     the ring's words on the control page, the ring after the frame slots, attach()
//                refusing a high-water mark of 0 or past the ring and a consumer word of 2;
//     wrap       the guest writes 20,000 frames (the ring wraps 625 times) while the consumer
//                reads 1-6 at a time with pauses; every frame arrives once, in order, whole
//                (each made from its own number: a torn or stale frame fails), never more than
//                the high-water mark unread, no wait timed out, none dropped;
//                (also at high-water 32, the whole ring: a frame being read is never overwritten);
//                a broken ring ends the case at once (first torn frame, 10 s at most), not at a kill;
//     high-water the consumer reads nothing: the guest stops at 8 written and waits (alive, no
//                timeout); one read lets it write the 9th at once; the same at 32 and 33;
//     stop       the app's stop request wakes the guest waiting at the high-water mark, at once;
//     stall      the consumer stops reading for 500 ms (wait_ms 100): one wait times out, the
//                guest then drops frames at once (counted) instead of waiting each one, and
//                writes again once the consumer reads; the frames seen and the dropped ones add
//                up, with one gap exactly as long as the drop count;
//     gone       the consumer process dies: the guest's wait times out and it sees the app gone;
//     bad        an audio_read ahead of audio_written is refused by both sides.
//   t_audio live|live-noconsumer <file> <out.raw> [options] -- <command...>
//     the app's side for a guest program: creates the boundary file with a consumer, reads the
//     audio ring on a thread of its own into <out.raw> and every frame on this one, runs the
//     command (the guest with --boundary <file>) until it ends, drains the ring, prints
//     "t_audio: <f> frames, <a> audio frames, timeouts guest <g> audio <t>, dropped <d>" and
//     "t_audio: audio_written <w>" and "t_audio: command exit <n>"; exits 0 when it could do that,
//     1 otherwise. live-noconsumer creates the file without a consumer (audio_consumer 0): the
//     guest must then write nothing to the ring (audio_written 0). Options: --wait-ms <n> the
//     boundary file's wait timeout in ms (default 2000), --high-water <n> the guest's unread
//     limit (default 8), --read-max <n> frames the audio thread reads at once (1-8, default 8)
//     and --read-pause-us <n> its sleep after each read (default 0: it reads as fast as the
//     guest writes). For the guest's end paths: --stop-at-wait <n> stops reading after n frames,
//     waits until the guest is at the high-water mark and asks it to stop; --gone-at-wait <n>
//     does the same but exits at once, releasing the app's lock as its death does (the command
//     then runs on without the app, so the caller waits for the guest's exit itself); and
//     --bad-read <n> sets audio_read <n> before the command starts and reads nothing.
#include "boundary.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {

using namespace boundary;

char g_path[4096];
int g_fail = 0;

#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);               \
      g_fail = 1;                                                      \
    }                                                                  \
  } while (0)

constexpr uint32_t kSamples = 2 * kAudioFrameSamples;   // s16 per frame

uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000 + uint64_t(t.tv_nsec) / 1000;
}
void sleep_us(uint32_t us) {
  struct timespec t = {time_t(us / 1000000), long(us % 1000000) * 1000};
  nanosleep(&t, nullptr);
}

// Frame k: its number in the first two samples, then samples only k makes.
void make(uint32_t k, int16_t* f) {
  f[0] = int16_t(k & 0xFFFF);
  f[1] = int16_t(k >> 16);
  uint32_t x = k * 0x9E3779B9u + 1;
  for (uint32_t j = 2; j < kSamples; ++j) {
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    f[j] = int16_t(x);
  }
}
// The frame's number, or UINT32_MAX when its samples are not one frame's.
uint32_t number(const int16_t* f) {
  const uint32_t k = uint16_t(f[0]) | uint32_t(uint16_t(f[1])) << 16;
  int16_t want[kSamples];
  make(k, want);
  return memcmp(want, f, sizeof want) == 0 ? k : UINT32_MAX;
}

bool make_file(uint32_t wait_ms, Map* m, bool consumer = true) {
  const char* why = "";
  if (!create(g_path, wait_ms, m, &why, consumer)) {
    printf("FAIL create: %s\n", why);
    return false;
  }
  return true;
}
void unmap(Map& m) {
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// The guest's side in a child: writes frames from..from+count-1, sleeping `pause_us` after each;
// exits with the number of the first result that was not kWritten (kDropped counted, not an
// end), 0 when every frame was written or dropped.
[[noreturn]] void guest(uint32_t count, uint32_t pause_us) {
  Map g;
  const char* why;
  if (!attach(g_path, &g, &why)) _exit(10);
  AudioWriter w;
  int16_t f[kSamples];
  for (uint32_t k = 0; k < count; ++k) {
    make(k, f);
    const Audio a = write_audio(g, w, f);
    if (a != Audio::kWritten && a != Audio::kDropped) _exit(20 + int(a));
    if (pause_us != 0) sleep_us(pause_us);
  }
  _exit(0);
}
int child_exit(pid_t p) {
  int status = 0;
  while (waitpid(p, &status, 0) < 0) {
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

void layout() {
  CHECK(offsetof(Control, audio_written) == 0x200 && offsetof(Control, audio_read) == 0x240);
  CHECK(offsetof(Control, audio_signal) == 0x280 && offsetof(Control, audio_ring_frames) == 0x2c0);
  CHECK(offsetof(Control, audio_high_water) == 0x2cc && offsetof(Control, audio_consumer) == 0x2d0);
  CHECK(offsetof(Control, audio_timeouts) == 0x300 && offsetof(Control, audio_dropped) == 0x304);
  CHECK(kLayoutVersion == 11 && kAudioRingOffset == 0x1000 + 3 * kFrameSlotBytes);
  CHECK(kFileBytes == kAudioRingOffset + 32 * 640 && kAudioHighWater == 8);
  Map m;
  if (!make_file(2000, &m)) return;
  CHECK(m.control->audio_consumer == 1 && m.control->audio_high_water == 8 &&
        m.control->audio_ring_frames == 32 && m.control->audio_frame_samples == 160 &&
        m.control->audio_rate == 32728);
  CHECK(reinterpret_cast<uint8_t*>(audio_entry(m, 33)) == m.base + 0x1801000 + 640);
  Map g;
  const char* why;
  CHECK(attach(g_path, &g, &why));
  unmap(g);
  const uint32_t refused[] = {0u, 33u};
  for (const uint32_t v : refused) {
    m.control->audio_high_water = v;
    CHECK(!attach(g_path, &g, &why));
    if (g.base != nullptr) unmap(g), g = Map();
  }
  m.control->audio_high_water = 8;
  m.control->audio_consumer = 2;
  CHECK(!attach(g_path, &g, &why));
  if (g.base != nullptr) unmap(g);
  unmap(m);
  Map n;   // without a consumer the word is 0
  if (!make_file(2000, &n, false)) return;
  CHECK(n.control->audio_consumer == 0);
  unmap(n);
}

void wrap(uint32_t hw, uint32_t kFrames) {
  Map m;
  if (!make_file(2000, &m)) return;
  m.control->audio_high_water = hw;
  const pid_t p = fork();
  if (p == 0) guest(kFrames, 0);
  Control& c = *m.control;
  int16_t buf[6 * kSamples];
  uint32_t want = 0, torn = 0, over = 0, reads = 0;
  uint32_t x = 12345;
  const uint64_t t0 = now_us();
  // Ends at the first broken frame or index, or after 10 s (a healthy run takes well under 1 s).
  while (want < kFrames && torn == 0 && over == 0 && now_us() - t0 < 10000000) {
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    if (load(c.audio_written) - load(c.audio_read) > c.audio_high_water) ++over;
    bool bad;
    const uint32_t n = read_audio(m, buf, 1 + x % 6, &bad);
    CHECK(!bad);
    ++reads;
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t k = number(buf + i * kSamples);
      if (k != want) ++torn;
      want = k == UINT32_MAX ? want + 1 : k + 1;
    }
    if (x % 8 == 0) sleep_us(x % 200);   // pauses: the guest meets the high-water mark often
  }
  if (want < kFrames) request_stop(m);   // the guest ends at once instead of waiting at the mark
  const int code = child_exit(p);
  printf("wrap (high-water %u): %u frames read in %u reads, %u not the next frame or not whole, %u reads saw more "
         "than the high-water mark unread, timeouts %u, dropped %u\n",
         hw, want, reads, torn, over, c.audio_timeouts, c.audio_dropped);
  CHECK(code == 0 && want == kFrames && torn == 0 && over == 0);
  CHECK(c.audio_written == kFrames && c.audio_read == kFrames);
  CHECK(c.audio_timeouts == 0 && c.audio_dropped == 0);
  unmap(m);
}

void high_water(uint32_t hw) {
  Map m;
  if (!make_file(2000, &m)) return;
  m.control->audio_high_water = hw;
  const pid_t p = fork();
  if (p == 0) guest(hw + 1, 0);
  Control& c = *m.control;
  sleep_us(300000);
  int status;
  const bool alive = waitpid(p, &status, WNOHANG) == 0;
  const uint32_t written = load(c.audio_written);
  int16_t buf[kSamples];
  bool bad;
  const uint64_t t0 = now_us();
  const uint32_t n = read_audio(m, buf, 1, &bad);
  while (load(c.audio_written) < hw + 1 && now_us() - t0 < 5000000) {
  }
  const uint64_t woke = now_us() - t0;
  const int code = child_exit(p);
  printf("high-water %u: %u written while nothing was read (guest waiting: %d); after one read "
         "the next in %llu us; timeouts %u\n",
         hw, written, int(alive), (unsigned long long)woke, c.audio_timeouts);
  CHECK(alive && written == hw && n == 1 && number(buf) == 0);
  CHECK(code == 0 && load(c.audio_written) == hw + 1 && woke < 500000 && c.audio_timeouts == 0);
  unmap(m);
}

void stop() {
  Map m;
  if (!make_file(2000, &m)) return;
  const pid_t p = fork();
  if (p == 0) guest(100, 0);
  Control& c = *m.control;
  sleep_us(200000);
  const uint32_t written = load(c.audio_written);
  const uint64_t t0 = now_us();
  request_stop(m);
  const int code = child_exit(p);
  const uint64_t took = now_us() - t0;
  printf("stop: the guest waiting at %u frames ended %llu us after the request, exit %d, "
         "timeouts %u\n", written, (unsigned long long)took, code, c.audio_timeouts);
  CHECK(written == 8 && code == 20 + int(Audio::kStop) && took < 1000000 && c.audio_timeouts == 0);
  unmap(m);
}

void stall() {
  constexpr uint32_t kFrames = 400;
  Map m;
  if (!make_file(100, &m)) return;
  const pid_t p = fork();
  if (p == 0) guest(kFrames, 2000);   // about 2 ms a frame: a guest whose clock goes on
  Control& c = *m.control;
  int16_t buf[kSamples * 4];
  uint32_t seen = 0, gaps = 0, gap = 0, torn = 0, last = UINT32_MAX;
  bool stalled = false;
  const uint64_t t0 = now_us();
  int status = 0;
  bool ended = false;
  for (;;) {
    if (!stalled && seen >= 50) {
      stalled = true;
      sleep_us(500000);   // the consumer stops reading
    }
    if (!ended) ended = waitpid(p, &status, WNOHANG) == p;
    bool bad;
    const uint32_t n = read_audio(m, buf, 4, &bad);
    CHECK(!bad);
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t k = number(buf + i * kSamples);
      if (k == UINT32_MAX || (last != UINT32_MAX && k <= last)) {
        ++torn;
        continue;
      }
      if (k != last + 1) ++gaps, gap += k - last - 1;
      last = k, ++seen;
    }
    if (ended && n == 0) break;
    if (n == 0) sleep_us(500);
    if (now_us() - t0 > 30000000) break;
  }
  const uint64_t took = now_us() - t0;
  const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  printf("stall: %u frames seen, %u dropped, %u gap(s) of %u frames, %u torn, timeouts %u, the "
         "guest's %u frames took %llu ms\n", seen, c.audio_dropped, gaps, gap, torn,
         c.audio_timeouts, kFrames, (unsigned long long)(took / 1000));
  CHECK(ended && code == 0 && torn == 0);
  CHECK(c.audio_timeouts == 1 && c.audio_dropped > 0 && seen + c.audio_dropped == kFrames);
  CHECK(gaps == 1 && gap == c.audio_dropped && last == kFrames - 1);
  unmap(m);
}

// gone: the app (a child here) creates the file, reads three frames and dies without a word.
void gone() {
  int ready[2];
  if (pipe(ready) != 0) return;
  const pid_t app = fork();
  if (app == 0) {
    Map m;
    if (!make_file(200, &m)) _exit(1);
    if (write(ready[1], "r", 1) != 1) _exit(1);
    int16_t buf[kSamples];
    bool bad;
    uint32_t got = 0;
    const uint64_t t0 = now_us();
    while (got < 3 && now_us() - t0 < 5000000) got += read_audio(m, buf, 1, &bad);
    _exit(got == 3 ? 0 : 1);   // dies holding its lock: the kernel releases it
  }
  char r;
  CHECK(read(ready[0], &r, 1) == 1);
  Map g;
  const char* why;
  if (!attach(g_path, &g, &why)) {
    CHECK(false);
    return;
  }
  AudioWriter w;
  int16_t f[kSamples];
  Audio a = Audio::kWritten;
  uint32_t k = 0;
  const uint64_t t0 = now_us();
  for (; k < 1000 && a == Audio::kWritten; ++k) {
    make(k, f);
    a = write_audio(g, w, f);
  }
  const uint64_t took = now_us() - t0;
  const int code = child_exit(app);
  printf("gone: the guest saw the app gone at frame %u after %llu us, %u timeouts\n", k - 1,
         (unsigned long long)took, g.control->audio_timeouts);
  CHECK(code == 0 && a == Audio::kGone && k - 1 == 11 && g.control->audio_timeouts == 1);
  CHECK(took < 2000000);
  unmap(g);
}

void bad() {
  Map m;
  if (!make_file(2000, &m)) return;
  Control& c = *m.control;
  store(c.audio_read, 1);   // ahead of audio_written (0)
  AudioWriter w;
  int16_t f[kSamples] = {};
  CHECK(write_audio(m, w, f) == Audio::kBad && c.audio_written == 0);
  bool b;
  CHECK(read_audio(m, f, 1, &b) == 0 && b);
  unmap(m);
}

int tests(const char* dir) {
  snprintf(g_path, sizeof g_path, "%s/audio.bin", dir);
  layout();
  wrap(8, 20000);
  wrap(32, 20000);
  high_water(8);
  high_water(32);
  stop();
  stall();
  gone();
  bad();
  unlink(g_path);
  if (g_fail) return 1;
  printf("PASS audio\n");
  return 0;
}

// --- live ---------------------------------------------------------------------------------------
Map g_live;
FILE* g_raw = nullptr;
bool g_live_end = false;   // __atomic: set by the main thread, read by the audio thread
uint32_t g_audio_frames = 0;
bool g_audio_bad = false;
uint32_t g_audio_read_max = 8;
uint32_t g_audio_pause_us = 0;
enum class LiveAction { kNone, kStop, kGone };
LiveAction g_live_action = LiveAction::kNone;
uint32_t g_live_action_after = 0;
int64_t g_bad_read = -1;

bool parse_u32(const char* text, uint32_t* out) {
  if (text == nullptr || *text < '0' || *text > '9') return false;
  char* end = nullptr;
  const unsigned long v = strtoul(text, &end, 10);
  if (*end != 0 || v > 0xFFFFFFFFul) return false;
  *out = uint32_t(v);
  return true;
}

void* audio_thread(void*) {
  int16_t buf[8 * kSamples];
  for (;;) {
    // Loaded before the read: a guest that ended before it has written all it will write.
    const bool end = __atomic_load_n(&g_live_end, __ATOMIC_ACQUIRE);
    if (g_live_action != LiveAction::kNone && g_audio_frames >= g_live_action_after) {
      // Stop reading and wait until the guest has filled the ring and is waiting on it.
      Control& c = *g_live.control;
      const uint64_t t0 = now_us();
      while (!__atomic_load_n(&g_live_end, __ATOMIC_ACQUIRE) &&
             load(c.audio_written) - load(c.audio_read) < c.audio_high_water &&
             now_us() - t0 < 10000000)
        sleep_us(1000);
      if (__atomic_load_n(&g_live_end, __ATOMIC_ACQUIRE)) return nullptr;
      sleep_us(50000);   // the guest's next audio frame has entered its wait by now
      if (__atomic_load_n(&g_live_end, __ATOMIC_ACQUIRE)) return nullptr;
      if (g_live_action == LiveAction::kStop) {
        request_stop(g_live);
        return nullptr;
      }
      // The app dies at once: the process's descriptors and mappings go, releasing its lock.
      printf("t_audio: dying at the audio ring wait\n");
      _exit(0);
    }
    bool bad;
    const uint32_t n = read_audio(g_live, buf, g_audio_read_max, &bad);
    if (bad) g_audio_bad = true;
    if (n != 0 && fwrite(buf, 2 * kSamples, n, g_raw) != n) g_audio_bad = true;
    g_audio_frames += n;
    if (n == 0 && (end || bad)) return nullptr;
    if (n == 0) sleep_us(g_audio_pause_us != 0 && g_audio_pause_us < 1000 ? g_audio_pause_us : 1000);
    else if (g_audio_pause_us != 0) sleep_us(g_audio_pause_us);
  }
}

int live(int argc, char** argv, bool consumer) {
  if (argc < 6) {
    printf("usage: t_audio live|live-noconsumer <file> <out.raw> [options] -- <command...>\n");
    return 1;
  }
  uint32_t wait_ms = 2000, high_water = kAudioHighWater;
  g_audio_read_max = 8;
  g_audio_pause_us = 0;
  g_live_action = LiveAction::kNone;
  g_live_action_after = 0;
  g_bad_read = -1;
  int at = 4;
  while (at < argc && strcmp(argv[at], "--") != 0) {
    uint32_t v = 0;
    if (strcmp(argv[at], "--wait-ms") == 0 && at + 1 < argc && parse_u32(argv[at + 1], &v) &&
        v != 0) {
      wait_ms = v, at += 2;
    } else if (strcmp(argv[at], "--high-water") == 0 && at + 1 < argc &&
               parse_u32(argv[at + 1], &v) && v >= 1 && v <= kAudioRingFrames) {
      high_water = v, at += 2;
    } else if (strcmp(argv[at], "--read-max") == 0 && at + 1 < argc &&
               parse_u32(argv[at + 1], &v) && v >= 1 && v <= 8) {
      g_audio_read_max = v, at += 2;
    } else if (strcmp(argv[at], "--read-pause-us") == 0 && at + 1 < argc &&
               parse_u32(argv[at + 1], &v)) {
      g_audio_pause_us = v, at += 2;
    } else if (strcmp(argv[at], "--stop-at-wait") == 0 && at + 1 < argc &&
               g_live_action == LiveAction::kNone && g_bad_read < 0 &&
               parse_u32(argv[at + 1], &v)) {
      g_live_action = LiveAction::kStop, g_live_action_after = v, at += 2;
    } else if (strcmp(argv[at], "--gone-at-wait") == 0 && at + 1 < argc &&
               g_live_action == LiveAction::kNone && g_bad_read < 0 &&
               parse_u32(argv[at + 1], &v)) {
      g_live_action = LiveAction::kGone, g_live_action_after = v, at += 2;
    } else if (strcmp(argv[at], "--bad-read") == 0 && at + 1 < argc &&
               g_live_action == LiveAction::kNone && g_bad_read < 0 &&
               parse_u32(argv[at + 1], &v)) {
      g_bad_read = int64_t(v), at += 2;
    } else {
      printf("usage: t_audio live|live-noconsumer <file> <out.raw> [options] -- <command...>\n");
      return 1;
    }
  }
  if (at >= argc || strcmp(argv[at], "--") != 0 || at + 1 >= argc) {
    printf("usage: t_audio live|live-noconsumer <file> <out.raw> [options] -- <command...>\n");
    return 1;
  }
  const char* why = "";
  if (!create(argv[2], wait_ms, &g_live, &why, consumer, high_water)) {
    printf("FAIL create: %s\n", why);
    return 1;
  }
  g_raw = fopen(argv[3], "wb");
  if (g_raw == nullptr) return 1;
  if (g_bad_read >= 0) store(g_live.control->audio_read, uint32_t(g_bad_read));
  pthread_t t;
  const bool read_thread = g_bad_read < 0;
  if (read_thread && pthread_create(&t, nullptr, audio_thread, nullptr) != 0) return 1;
  const pid_t child = fork();
  if (child == 0) {
    execvp(argv[at + 1], argv + at + 1);
    _exit(127);
  }
  uint32_t k = 0;
  int status = 0;
  bool reaped = false;
  for (;;) {
    const uint8_t* record;
    uint32_t size;
    bool bad;
    const Next r = next(g_live, k, &record, &size, &bad, &why);
    if (r == Next::kFrame) {
      done(g_live, k++);
      continue;
    }
    if (r == Next::kStopped) {
      if (bad) printf("FAIL frame %u: %s\n", k, why);
      break;
    }
    if (waitpid(child, &status, WNOHANG) == child) {   // ended without a word
      reaped = true;
      break;
    }
  }
  if (!reaped)
    while (waitpid(child, &status, 0) < 0) {
    }
  __atomic_store_n(&g_live_end, true, __ATOMIC_RELEASE);
  if (read_thread) pthread_join(t, nullptr);
  fclose(g_raw);
  const Control& c = *g_live.control;
  printf("t_audio: %u frames, %u audio frames, timeouts guest %u audio %u, dropped %u%s\n", k,
         g_audio_frames, c.guest_timeouts, c.audio_timeouts, c.audio_dropped,
         g_audio_bad ? ", FAIL audio ring" : "");
  printf("t_audio: audio_written %u\n", c.audio_written);
  printf("t_audio: command exit %d\n", WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
  return g_audio_bad ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc >= 2 && strcmp(argv[1], "live") == 0) return live(argc, argv, true);
  if (argc >= 2 && strcmp(argv[1], "live-noconsumer") == 0) return live(argc, argv, false);
  if (argc != 2) {
    printf("usage: t_audio <dir> | t_audio live|live-noconsumer <file> <out.raw> [options] -- <cmd...>\n");
    return 1;
  }
  return tests(argv[1]);
}
