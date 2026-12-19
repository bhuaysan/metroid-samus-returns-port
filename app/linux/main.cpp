// msr-linux: the app's portable core (app/jni/app.cpp, app_core.h) on Linux - the RG DS under
// BananaOS. The two 3DS screens go to two DRM connectors by KMS, each a GBM surface with an EGL
// window surface on EGL_PLATFORM_GBM_KHR, shown by page flips and paced and measured on their
// events (kms.h, platform_linux.cpp); the log goes to stderr; the run is the core's, started from
// the command line (cli.h) and ended by its own end, SIGINT, SIGTERM or the home key. The sound
// goes to an ALSA PCM (audio_alsa.cpp); the input comes from evdev (evdev.h; its reader thread
// is the input thread of app/jni/input.h); the gyro is a stand-in (standins.cpp).
//
// This loop is msr-linux's UI thread (app_core.h: the core's entry points): it ends the run on
// the home key held for 1.5 s and pauses it while the lid is closed.
//   Lid: as Android's lifecycle does it - the shell closed turns the RG DS's screen off, the
//   platform tells the game SLEEP and pauses the run (core::pause: the surfaces released, the
//   guest waits on its full frame queue), and resuming resumes it. Here the reader tells the
//   game SLEEP and releases the buttons as the lid closes (evdev.cpp), and this loop pauses the
//   run then and resumes it (core::resume, linux_platform::attach) when the lid opens. A run
//   started with the lid closed is paused at once.
//   Home: Android's HOME and BACK move the task to the back with the run paused, and the
//   launcher shows; msr-linux has no task to keep in the background, so the home key, held, ends
//   the run as SIGTERM does and the program exits, back to whatever started it (BananaOS's
//   menu). What the game has not saved is lost, as when Android ends a task left in the
//   background.
//   Volume: not read - bananad holds gpio-keys-volume and sets the volume itself; msr-linux does
//   not fight it.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "app_core.h"
#include "app_log.h"
#include "audio_linux.h"
#include "cli.h"
#include "drm_ops.h"
#include "evdev.h"
#include "input.h"
#include "kms.h"
#include "menu.h"
#include "message.h"
#include "pcm.h"
#include "platform_linux.h"
#include "prelink.h"

// app_log.h on Linux: one line on stderr, written whole by one write().
void app_log(const char* fmt, ...) {
  char line[4096];
  va_list a;
  va_start(a, fmt);
  int n = vsnprintf(line, sizeof line - 1, fmt, a);
  va_end(a);
  if (n < 0) return;
  if (size_t(n) > sizeof line - 2) n = int(sizeof line - 2);
  line[n++] = '\n';
  (void)!write(2, line, size_t(n));
}

namespace {
kms::Device* g_device = nullptr;
std::atomic<int> g_signal{0};
void on_signal(int s) { g_signal.store(s); }
}  // namespace

// The EGL display of the GBM device; the other platform functions are platform_linux.cpp's.
namespace platform {
EGLDisplay egl_display() {
  return eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, kms::gbm(g_device), nullptr);
}
}  // namespace platform

int main(int argc, char** argv) {
  cli::Options o;
  char err[512];
  const int p = cli::parse(argc, argv, &o, err, sizeof err);
  if (p == 1) {
    fputs(cli::usage(), stdout);
    return 0;
  }
  if (p != 0) {
    LOG("%s", err);
    fputs(cli::usage(), stderr);
    return 2;
  }
  // Before the first EGL/GBM call: Mesa reads PAN_MESA_DEBUG and MESA_SHADER_CACHE_DIR when the
  // driver loads.
  if (strcmp(o.pan_debug, "-") != 0) {
    setenv("PAN_MESA_DEBUG", o.pan_debug, 1);
    LOG("msr-linux: PAN_MESA_DEBUG=%s (--pan-debug)", o.pan_debug);
  }
  if (o.files != nullptr) {
    char cache[1100], note[1300];
    const int m = cli::mesa_cache(o.files, getenv("MESA_SHADER_CACHE_DIR"), cache, sizeof cache,
                                  note, sizeof note);
    if (m == 1) setenv("MESA_SHADER_CACHE_DIR", cache, 1);
    if (m == 2) LOG("%s", note);
  }
  g_device = kms::device_open(o.card, err, sizeof err);
  if (g_device == nullptr) {
    LOG("FAIL %s", err);
    return 1;
  }
  int nconn = 0, ncrtc = 0;
  const kms::Connector* conn = kms::connectors(g_device, &nconn);
  const uint32_t* crtc = kms::crtcs(g_device, &ncrtc);
  const char* const names[2] = {o.top, o.bottom};
  kms::Panel panels[2];
  if (!kms::choose(conn, nconn, crtc, ncrtc, names, panels, err, sizeof err)) {
    LOG("FAIL %s", err);
    kms::device_close(g_device);
    return 1;
  }
  if (o.message != nullptr) {
    // No game (message.h): the text, the answer on stdout, the panels left off for the menu.
    uint32_t mask = 0, key = 0;
    message::parse_keys(o.message_keys, &mask);  // checked by cli::parse
    char keys[160];
    message::keys_text(mask, keys, sizeof keys);
    const int r = message::show(g_device, panels, o.message,
                                o.message_bottom != nullptr ? o.message_bottom : keys, mask,
                                o.message_timeout, "/dev/input", &key, err, sizeof err);
    kms::device_close(g_device);
    if (r < 0) {
      LOG("FAIL %s", err);
      return 1;
    }
    printf("key=%s\n", message::key_name(key));
    return r == 1 ? 0 : 3;
  }
  struct sigaction sa = {};
  sa.sa_handler = on_signal;
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
  // The input, on the bottom panel's mode (the touch's surface).
  evdev::Reader reader;
  reader.open_all("/dev/input", o.touch, int(panels[1].width), int(panels[1].height));
  reader.set_verbose(o.input_log != 0 || o.input_check > 0);
  if (o.input_check > 0) {
    // The self-check: no game. The bottom screen counts as drawn over the whole panel, so a touch
    // logs the 3DS pixel it would give at 1:1 (the ship layout scales it to the same place).
    kms::device_close(g_device);
    input_place(0, 0, int(panels[1].width), int(panels[1].height), int(boundary::kTouchWidth));
    LOG("msr-linux: input check for %d s: %d devices; press, touch, close the lid", o.input_check,
        reader.count());
    reader.start();
    const struct timespec t = {0, 50000000};
    bool home = false;
    int lid = reader.lid();
    for (int i = 0; i < o.input_check * 20 && g_signal.load() == 0; ++i) {
      nanosleep(&t, nullptr);
      const bool held = reader.home_held(evdev::Reader::monotonic_ns());
      if (held && !home) LOG("msr-linux: home key held: would end the run");
      home = held;
      if (reader.lid() != lid) {
        lid = reader.lid();
        LOG("msr-linux: lid %s: would %s the run", lid == 1 ? "closed" : "open",
            lid == 1 ? "pause" : "resume");
      }
    }
    reader.stop();
    LOG("msr-linux: input check ended");
    return 0;
  }
  // The first start links the program list before the run (prelink.h): after the Mesa cache is
  // set (above) and before the run's KMS and GBM surfaces exist, so its text has the panels to
  // itself. Whatever it returns, the run starts (a program not linked ahead links in play),
  // unless a signal came during it.
  prelink::run(g_device, panels, o.files, o.romfs, o.image, &g_signal);
  if (g_signal.load() != 0) {
    LOG("msr-linux: signal %d before the run: nothing started", g_signal.load());
    kms::device_close(g_device);
    return 0;
  }
  linux_platform::open(kms::ops(g_device), panels, o.flip);
  audio::configure(pcm::alsa(), o.audio_device,
                   (unsigned long)o.audio_buffer_ms * audio::kRate / 1000);
  // The in-game menu's settings (menu.h, <files>/settings.txt): the top screen's size unless the
  // command line gives one (--native or --render), and the counter when the file has it on. The core reads the rest (the stick's dead zone) itself.
  menu::Settings chosen;
  char settings[1200];
  snprintf(settings, sizeof settings, "%s/settings.txt", o.files);
  const bool have_settings = menu::load(settings, &chosen);
  if (have_settings) {
    if (o.native < 0 && o.render[0] == 0) {
      const menu::Render& r = menu::kRenderList[chosen.render];
      o.native = r.native;
      for (int i = 0; i < 4; ++i) o.render[i] = r.render[i];
    }
    LOG("msr-linux: %s: top screen %s, counter %d, dead zone %d %%, language %s", settings,
        menu::kRenderList[chosen.render].name, chosen.counter,
        chosen.dead_zone, menu::language_name(chosen.language));
  }
  core::Start a = cli::start(o);
  if (have_settings && chosen.counter != 0) a.counter_on = 1;
  const uint32_t panel_w[2] = {panels[0].width, panels[1].width},
                 panel_h[2] = {panels[0].height, panels[1].height};
  cli::screens(&a, o, panel_w, panel_h);
  const uint64_t id = core::start(a);
  if (id == 0) {
    kms::device_close(g_device);
    return 1;
  }
  reader.start();
  const struct timespec tick = {0, 50000000};
  bool paused = false, by_home = false;
  while (core::running(id) && g_signal.load() == 0) {
    // A key held for evdev::kHomeHoldNs ends the run; no event comes while it is held, so each
    // poll asks the clock (the reader's timestamp is CLOCK_MONOTONIC). Not while the lid is
    // closed: the run is paused and the reader cleared the hold.
    if (!paused && reader.home_held(evdev::Reader::monotonic_ns())) {
      by_home = true;
      break;
    }
    const bool closed = reader.lid() == 1;
    if (closed && !paused) {
      LOG("msr-linux: lid closed: the run is paused");
      core::pause(id);
      paused = true;
    } else if (!closed && paused) {
      LOG("msr-linux: lid open: the run is resumed");
      core::resume(id, linux_platform::attach, nullptr);
      paused = false;
    }
    nanosleep(&tick, nullptr);
  }
  reader.stop();
  if (by_home) LOG("msr-linux: home key held %d ms: the run is ended", int(evdev::kHomeHoldNs / 1000000));
  if (g_signal.load() != 0) LOG("msr-linux: signal %d: the run is ended", g_signal.load());
  const char* end = core::ended(id);
  char line[800];
  snprintf(line, sizeof line, "%s", end != nullptr ? end : "");
  core::stop(id);
  if (line[0] != '\0') LOG("msr-linux: %s", line);
  kms::device_close(g_device);
  return 0;
}
