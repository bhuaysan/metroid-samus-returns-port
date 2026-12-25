// The app's core (app/jni/app.cpp) on msr-linux's platform (app/linux/platform_linux.cpp,
// kms.cpp) over a fake DRM device whose panels refresh at 60 Hz on the test's CLOCK_MONOTONIC
// (fake::virtual_clock: the frames, the replay's work and the waits for a flip move it, so the
// host's load changes no interval) and whose page flips complete at the first vblank after their
// submit, with that vblank's time in the event; EGL, GLES and the replay are tests/app/fake_platform.cpp's, sound, input and the gyro
// the stand-ins of app/linux/standins.cpp, the guest tests/app/fake_guest.cpp ("stepped": a
// frame arrives every refresh of the test's clock, a new picture every second one, the skip rule
// 4) - t_app's present-queue-run on Android's fake display, here on the panels' flips. A profiled run (profile 1): the core's
// MEASURE and WINDOW lines come from the flip events - every new picture's present time known
// (none never shown, at most the mode set's one lost per screen), on the refresh grid, the queued
// ones at their refresh and none earlier, nine in ten or more two refreshes apart and on time
// against the guest's VBlanks, the GPU completion and compositor times named as missing.
// With `native flip phase frame_ms`: the
// core at --native `native` (2: the queue margin), msr-linux's held flips as --flip
// `flip`, the bottom panel's vblanks `phase` ns after the top's (two CRTCs not in step), each
// replayed frame `frame_ms` ms of work; the same checks hold. At 2 1 3900000 6 they hold with the
// flips held together; with each held in its own present (--flip 0) the bottom's refresh comes a
// refresh after the top's hold and the pictures fall to three or more refreshes apart.
// Every run queues as msr-linux does (core::Start::pace 1, cli.cpp; t_linux_cli pins it).
// With a seventh argument `every` 3: the game draws a new picture every third
// guest VBlank and nothing for 20 frames once (a load pause): with pace 1 nine in ten intervals are
// three refreshes, on time, none early; the fixed spacing (pace 0) shows a fifth of them early.
// Usage: t_linux_core <scratch dir> <fake guest> [native flip phase frame_ms [every]]; prints
// "PASS linux_core" last.
#include <EGL/egl.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <vector>

#include "app_core.h"
#include "app_log.h"
#include "cli.h"
#include "fake.h"
#include "kms.h"
#include "ledger.h"
#include "platform_linux.h"
#include "preload_keys.h"

// app_log.h on the host: each line goes to the stand-in liblog (fake_audio.cpp), whose lines
// fake::log_lines and fake::log_wait read. On Android app_android.cpp defines it, on the device
// app/linux/main.cpp.
void app_log(const char* fmt, ...) {
  char line[4096];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  __android_log_print(ANDROID_LOG_INFO, "MSR", "%s", line);
}

// EGL_PLATFORM_GBM_KHR's window surface on the fake: the "GBM surface" is a fake native window.
EGLSurface eglCreatePlatformWindowSurface(EGLDisplay d, EGLConfig c, void* native, const EGLAttrib*) {
  return eglCreateWindowSurface(d, c, static_cast<ANativeWindow*>(native), nullptr);
}

namespace platform {
EGLDisplay egl_display() { return eglGetDisplay(EGL_DEFAULT_DISPLAY); }
}  // namespace platform

namespace {
int g_fail = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++g_fail;
  }
}

// --- the device: vblanks end at kBase + k * P on CLOCK_MONOTONIC --------------------------------
constexpr int64_t P = 16666666, VB = 1428571;  // the mode below: 800 x 525 at 25200 kHz
int64_t g_base = 0;
int64_t g_phase = 0;  // the bottom's vblanks this much after the top's
constexpr uint32_t kBottomCrtc = 51;  // panels(): the bottom (DSI-1) keeps CRTC 0, id 51
struct Flip {
  void* data;
  int64_t at;
};
std::vector<Flip> g_pending;  // the render thread's alone (the core's present lock)
int g_bo = 1;

int64_t mono() {
  timespec t = {};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
// The end of the first vblank that starts after `t`.
int64_t vblank_after(int64_t t) {
  int64_t k = (t + VB - g_base) / P + 1;
  if (g_base + (k - 1) * P - VB > t) --k;
  return g_base + k * P;
}
void* f_surface_create(void*, uint32_t, uint32_t, uint32_t) {
  return ANativeWindow_fromSurface(nullptr, nullptr);
}
void f_surface_destroy(void*, void* s) { ANativeWindow_release(static_cast<ANativeWindow*>(s)); }
void* f_lock_front(void*, void*) { return reinterpret_cast<void*>(intptr_t(g_bo++)); }
void f_release(void*, void*, void*) {}
int f_framebuffer(void*, void* bo, uint32_t* fb) {
  *fb = uint32_t(reinterpret_cast<intptr_t>(bo));
  return 0;
}
int f_set_crtc(void*, const kms::Panel&, uint32_t) { return 0; }
int f_page_flip(void*, uint32_t crtc, uint32_t, void* data) {
  const int64_t ph = crtc == kBottomCrtc ? g_phase : 0;
  g_pending.push_back(Flip{data, vblank_after(mono() - ph) + ph});
  return 0;
}
int f_wait_event(void*, int) {
  if (g_pending.empty()) return 0;
  const Flip f = g_pending.front();
  g_pending.erase(g_pending.begin());
  fake::sleep_until(f.at);
  kms::Screens::flipped(f.data, uint32_t(f.at / 1000000000), uint32_t(f.at % 1000000000 / 1000), 0);
  return 1;
}
int f_monotonic(void*) { return 1; }
int64_t f_now(void*) { return mono(); }
void f_sleep_until(void*, int64_t t) { fake::sleep_until(t); }
const kms::Ops kOps = {nullptr,       f_surface_create, f_surface_destroy, f_lock_front, f_release,
                       f_framebuffer, f_set_crtc,       f_page_flip,       f_wait_event, f_monotonic,
                       f_now,         f_sleep_until};

void panels(kms::Panel p[2]) {
  kms::Connector c[2] = {};
  for (int k = 0; k < 2; ++k) {
    c[k].id = 70u + uint32_t(k);
    snprintf(c[k].name, sizeof c[k].name, "DSI-%d", k + 1);
    c[k].connected = true;
    c[k].modes = 1;
    c[k].mode[0] = kms::Mode{640, 480, 60, true, 25200, 800, 525};
    c[k].possible_crtcs = 0x3;
    c[k].current_crtc = k;
  }
  const uint32_t crtcs[2] = {51, 52};
  const char* const names[2] = {"DSI-2", "DSI-1"};
  char err[256];
  check(kms::choose(c, 2, crtcs, 2, names, p, err, sizeof err), "the panels chosen");
}
}  // namespace

int main(int argc, char** argv) {
  // "unbounded" is the base run with core::Start::preload_reserve_mb 0.
  const bool unbounded = argc == 4 && strcmp(argv[3], "unbounded") == 0;
  const bool limited = argc == 4 && strcmp(argv[3], "limited") == 0;
  if (argc != 3 && !unbounded && !limited && argc != 7 && argc != 8) {
    printf("usage: t_linux_core <scratch dir> <fake guest> [unbounded | limited | native flip phase frame_ms "
           "[every]]\n");
    return 2;
  }
  const bool timed = argc >= 7;
  const int native = timed ? atoi(argv[3]) : 0;
  const int flip = timed ? atoi(argv[4]) : kms::Screens::kFlipPaired;
  g_phase = timed ? atoll(argv[5]) : 0;
  if (timed) fake::frame_ms(atoi(argv[6]));
  const int every = argc == 8 ? atoi(argv[7]) : 2;
  if (every != 2 && every != 3) {
    printf("FAIL linux_core: every is 2 or 3\n");
    return 2;
  }
  char dir[1024], files[1200], libs[1200], link[1300], guest[4096];
  snprintf(dir, sizeof dir, "%s/linux-core", argv[1]);
  snprintf(files, sizeof files, "%s/files", dir);
  snprintf(libs, sizeof libs, "%s/libs", dir);
  mkdir(dir, 0700), mkdir(files, 0700), mkdir(libs, 0700);
  snprintf(link, sizeof link, "%s/libguest.so", libs);
  unlink(link);
  if (realpath(argv[2], guest) == nullptr || symlink(guest, link) != 0) {
    printf("FAIL linux_core: cannot link the fake guest\n");
    return 1;
  }
  fake::virtual_clock();
  g_base = mono() + 3000000;
  kms::Panel p[2];
  panels(p);
  check(p[1].crtc_id == kBottomCrtc, "the bottom on CRTC 51");
  linux_platform::open(kOps, p, flip);
  fake::screen_change_every(every);  // a new picture every second guest frame, as the game draws
  if (every == 3) fake::screen_pause(150, 20);  // in the measure window: one load pause

  core::Start a = {};
  a.top_display = 0, a.bottom_display = 1;
  a.files = files, a.libs = libs;
  a.frames = 400, a.interval = 1, a.warmup_s = 1, a.measure_s = 3, a.wait_ms = 100;
  a.profile = 1, a.audio = 0, a.audio_hw = 8;
  a.image = "stepped", a.romfs = "", a.save = "save", a.input = "", a.fault = "";
  a.quiet_ms = 5000, a.skip = 4, a.place = 0, a.lever = 0, a.native_res = native, a.state = "";
  a.gyro = 0, a.gyro_sens = 100, a.apk_romfs = "", a.source_dir = "", a.shared_save = "";
  a.game_romfs = "", a.language = "";
  // msr-linux's profiled run as its command line gives it (cli.h): the GPU timer queries left
  // out, also where the GL has them.
  a.profile_off = cli::Options().profile_off;
  a.pace = 1;  // msr-linux's (cli.cpp start; t_linux_cli checks it)
  // The base run: the preload with a list of three keys (one given twice and a
  // broken line after them, which ends the list); the run's draws take the second key preloaded
  // and load a fourth: the list after the run is the fourth, the second, then the first and third.
  static const uint64_t kKeys[4] = {0x1111111111111111u, 0x22222222222222a2u, 0x3333333333333333u,
                                    0x44444444444444f4u};
  static const char* const kStages[2] = {"linked, preloaded", "linked"};
  static const uint64_t kDrawn[2] = {kKeys[1], kKeys[3]};
  char keys_path[1300];
  snprintf(keys_path, sizeof keys_path, "%s/shader-cache/preload.keys", files);
  // The pace-3 run preloads the same list under a reserve no device has (1 TB of
  // MemAvailable): the room is asked once and the preload ends before its first pair.
  const bool bounded_out = timed && every == 3;
  if (!timed || bounded_out) {
    char cache[1300];
    snprintf(cache, sizeof cache, "%s/shader-cache", files);
    mkdir(cache, 0700);
    FILE* f = fopen(keys_path, "w");
    check(f != nullptr, "preload.keys written");
    if (f != nullptr) {
      fprintf(f, "1111111111111111\n22222222222222a2\n1111111111111111\n3333333333333333\nzz\n"
                 "5555555555555555\n");
      fclose(f);
    }
    a.preload = 1;  // msr-linux's (cli.cpp start; t_linux_cli checks it)
    // Bounded by MemAvailable as msr-linux's is (cli.h kPreloadReserveMb), here
    // 1 MB, which the test's host has.
    // The unbounded run gives 0, which passes fshader::preload no room.
    a.preload_limit = limited ? 2 : 0;
    a.preload_reserve_mb = bounded_out ? 1 << 20 : unbounded ? 0 : 1;
    if (!bounded_out) fake::preload_draws(kStages, kDrawn, 2);
  }
  fake::timer(1);
  const uint64_t id = core::start(a);
  check(id != 0, "the run started");
  const char* end = fake::log_wait("END ", 20000);
  check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run ended ok");
  core::stop(id);

  check(fake::log_lines("display clock: Linux KMS page-flip events (DRM_CAP_TIMESTAMP_MONOTONIC 1)") == 1,
        "the run names its display clock");
  check(fake::log_lines("present: new pictures queued two refreshes apart on the display's clock") == 1,
        "the core queues its pictures on the panels' clock");
  check(fake::log_lines("display clock: the top screen's present times collected") >= 1 &&
            fake::log_lines("display clock: the bottom screen's present times collected") >= 1,
        "both screens' present times collected");
  static const char* const kScreens[] = {"top", "bottom"};
  for (const char* screen : kScreens) {
    char prefix[80];
    snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
    const char* d = fake::log_wait(prefix, 0);
    unsigned n = 0, c[5] = {}, same = 9, never = 9, lost = 9, at = 0, later = 9, earlier = 9;
    unsigned on = 0, late = 0, late2 = 0, early = 0, pauses = 0;
    double off = 9;
    check(d != nullptr &&
              sscanf(d + strlen(prefix),
                     "%u intervals between new pictures shown; in refreshes: 1: %u, 2: %u, 3: %u, "
                     "4+: %u; in the same refresh %u, never shown %u, present time lost %u; the "
                     "largest distance of an interval from whole refreshes %lf ms; queued: at "
                     "their refresh %u, later %u, earlier %u; against the guest's VBlanks: on time "
                     "%u, late %u (by 2 or more refreshes %u), early %u, load pauses %u",
                     &n, &c[1], &c[2], &c[3], &c[4], &same, &never, &lost, &off, &at, &later,
                     &earlier, &on, &late, &late2, &early, &pauses) == 17,
          "a MEASURE pictures on the display line per screen");
    printf("linux_core: %s: %u intervals (2: %u), lost %u, off %.3f ms; queued at %u, later %u, "
           "earlier %u; on time %u, late %u (2+ %u), early %u, pauses %u\n",
           screen, n, c[2], lost, off, at, later, earlier, on, late, late2, early, pauses);
    check(n >= (every == 2 ? 60u : 40u), "at least 60 (40) intervals between new pictures in the 3 s window");
    check(never == 0 && lost <= 1, "every picture's present time known but the mode set's");
    check(off < 0.01, "the present times on the panel's refresh grid (the events' times)");
    check(at * 10 >= n * 9 && earlier == 0, "the queued pictures at their refresh, none earlier");
    if (every == 2)
      check(c[2] * 10 >= n * 9 && on * 10 >= (on + late + early) * 9,
            "nine in ten pictures two refreshes apart and on time against the guest's VBlanks");
    else
      check(c[3] * 10 >= (n - pauses) * 9 && on * 10 >= (on + late + early) * 9 && early == 0 &&
                pauses >= 1,
            "pace 1: pictures 3 guest VBlanks apart nine in ten 3 refreshes apart and on time, "
            "none early, the load pause counted apart");
  }
  check(fake::log_lines("MEASURE gpu done, top: no completion times") == 1,
        "the GPU's completion named as missing");
  const char* comp = fake::log_wait("MEASURE compositor, top: ", 0);
  check(comp != nullptr &&
            strstr(comp, "times not supported: rendering complete, latch, first composition "
                         "start, its GPU finished, last composition start") != nullptr,
        "the compositor's times named as missing");
  const char* w = fake::log_wait("WINDOW 1 s: ", 0);
  check(w != nullptr && strstr(w, "on the display top: on time ") != nullptr,
        "a WINDOW line with the display's counts");
  // The render thread's ledger line of the same second: its wall parts sum to its total, which is
  // the second (ledger.h), each part named.
  const char* led = fake::log_wait("LEDGER 1 s: ", 0);
  double total = 0, sum = 0, v = 0;
  int named = 0;
  if (led != nullptr && sscanf(led, "LEDGER 1 s: wall total %lf", &total) == 1) {
    const char* q = strstr(led, "; wall ms") + 9;
    const char* end = strstr(q, "; cpu ms");
    for (int p = 0; p < ledger::kParts; ++p) {
      char key[40];
      snprintf(key, sizeof key, " %s ", ledger::name(p));
      const char* f = strstr(q, key);
      if (f != nullptr && f < end && sscanf(f + strlen(key), "%lf", &v) == 1) sum += v, ++named;
    }
  }
  check(named == ledger::kParts && sum > total - 1.0 && sum < total + 1.0 && total > 900.0 &&
            total < 1200.0,
        "a LEDGER line: every part named, the wall parts sum to the second's wall time");
  check(led != nullptr && strstr(led, "; replay stages ") != nullptr,
        "the LEDGER line gives the replay's stages beside the replay part");
  check(fake::log_lines("GL_EXT_disjoint_timer_query yes") == 1 &&
            fake::log_lines("GPU timer: left out of this measured run (profile-off 1)") == 1 &&
            fake::log_lines("GPU timer: TIME_ELAPSED queries") == 0 &&
            fake::log_lines("MEASURE gpu (timer queries)") == 0,
        "the GPU timer queries left out of msr-linux's profiled run, the GL having them");
  if (!timed) {
    uint64_t got[8];
    const uint32_t n = fake::preloaded(got, 8);
    const uint32_t wanted = limited ? 2 : 3;
    check(n == wanted && got[0] == kKeys[0] && got[1] == kKeys[1] && (limited || got[2] == kKeys[2]),
          "preload: the list's keys preloaded before play, each once, none past a broken line");
    check(fake::log_lines(limited ? "shader preload: 2 of 3 listed pairs loaded before play in "
                                  : "shader preload: 3 of 3 listed pairs loaded before play in ") == 1,
          "the preload logged with its count");
    if (!unbounded) {
      check(fake::preload_room_asks() == wanted &&
                fake::log_lines("shader preload: within the reserve of 1 MB (MemAvailable ") == 1,
            "the preload asked the room before each attempted pair, within the reserve");
    } else {
      // A reserve of 0 passes no room, every listed pair is loaded and
      // no reserve line is logged, as before the bound.
      check(fake::preload_room_asks() == 0 && fake::log_lines("shader preload: within ") == 0 &&
                fake::log_lines("shader preload: stopped by ") == 0,
            "reserve 0: no room asked, no reserve logged, all 3 pairs loaded");
    }
    // preload_keys.h's MemAvailable and room, on /proc/meminfo-format files.
    char mi[1300];
    snprintf(mi, sizeof mi, "%s/meminfo", dir);
    auto meminfo = [&](const char* text) {
      FILE* m = fopen(mi, "w");
      if (m != nullptr) fputs(text, m), fclose(m);
    };
    uint64_t kb = 7;
    meminfo("MemTotal:        1004964 kB\nMemFree:          500000 kB\n"
            "MemAvailable:     409600 kB\nBuffers:              0 kB\n");
    check(preload_mem_available_kb(mi, &kb) && kb == 409600u, "MemAvailable read in kB");
    check(preload_room(mi, 400, &kb) && kb == 409600u, "400 MB available: room under a 400 MB reserve");
    meminfo("MemTotal:        1004964 kB\nMemAvailable:     409599 kB\n");
    check(!preload_room(mi, 400, &kb) && kb == 409599u, "1 kB short of the reserve: no room");
    meminfo("MemTotal:        1004964 kB\nMemFree:          900000 kB\n");
    check(!preload_room(mi, 1, &kb) && kb == 0u, "no MemAvailable line: no room, 0 kB");
    unlink(mi);
    check(!preload_room(mi, 1, &kb) && kb == 0u, "no file: no room");
    check(preload_mem_available_kb("/proc/meminfo", &kb) && kb > 0u,
          "this host's /proc/meminfo has MemAvailable");
    check(fake::log_lines(limited ? "shader preload: 1 taken by draws, 1 dropped untaken; 2 pair loads this run"
                                  : "shader preload: 1 taken by draws, 2 dropped untaken; 2 pair loads this run") == 1,
          "the run's end logs the preloaded programs taken and dropped");
    uint64_t list[8];
    const uint32_t m = preload_keys_read(keys_path, list, 8);
    check(m == 4 && list[0] == kKeys[3] && list[1] == kKeys[1] && list[2] == kKeys[0] &&
              list[3] == kKeys[2],
          "preload.keys after the run: its draws' pairs newest first, then the earlier keys");
    // The list's cap: 300 keys used, the newest 256 kept, newest first.
    uint64_t used[300];
    for (uint32_t i = 0; i < 300; ++i) used[i] = 1000u + i;
    check(preload_keys_write(keys_path, used, 300, list, m), "a long list written");
    uint64_t big[400];
    const uint32_t nb = preload_keys_read(keys_path, big, 400);
    check(nb == kPreloadKeys && big[0] == 1299u && big[kPreloadKeys - 1] == 1299u - (kPreloadKeys - 1),
          "preload.keys holds the 256 most recently used keys");
    // A list longer than the reader's cap (a file not written by
    // preload_keys_write) gives the first `cap` keys and writes nothing past them (play() reads
    // into an array of kPreloadKeys).
    FILE* f = fopen(keys_path, "w");
    check(f != nullptr, "a 300-key list written by hand");
    if (f != nullptr) {
      for (uint32_t i = 0; i < 300; ++i) fprintf(f, "%016llx\n", (unsigned long long)(5000u + i));
      fclose(f);
    }
    for (uint32_t i = 0; i < 400; ++i) big[i] = 7u;
    const uint32_t nc = preload_keys_read(keys_path, big, kPreloadKeys);
    check(nc == kPreloadKeys && big[0] == 5000u && big[kPreloadKeys - 1] == 5000u + kPreloadKeys - 1 &&
              big[kPreloadKeys] == 7u,
          "a list past the cap: its first 256 keys read, nothing written past the cap");
  } else if (bounded_out) {
    uint64_t got[8];
    check(fake::preloaded(got, 8) == 0 && fake::preload_room_asks() == 1 &&
              fake::log_lines("shader preload: 0 of 3 listed pairs loaded before play in ") == 1 &&
              fake::log_lines("shader preload: stopped by the reserve of 1048576 MB (MemAvailable ") == 1,
          "a reserve above MemAvailable: the room asked once, no pair preloaded, the stop logged");
  } else {
    // A run with core::Start::preload 0 never calls
    // fshader::preload and says so once.
    uint64_t got[8];
    check(fake::preloaded(got, 8) == 0xFFFFFFFFu && fake::log_lines("shader preload: off (") == 1,
          "preload 0: no pair preloaded, the switch's off line logged");
  }
  if (g_fail != 0) {
    printf("FAIL linux_core: %d checks\n", g_fail);
    return 1;
  }
  printf("PASS linux_core\n");
  return 0;
}
