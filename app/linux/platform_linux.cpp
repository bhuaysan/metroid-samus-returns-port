// msr-linux's platform functions (platform_linux.h): the windows, the presents and the
// display's clock on KMS.
#include "platform_linux.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "app_core.h"
#include "app_log.h"
#include "ledger.h"

static_assert(kms::Screens::kPending == platform::kStampPending &&
                  kms::Screens::kNotShown == platform::kStampInvalid,
              "the screens' frame times are app_core.h's");

namespace {
kms::Screens g_screens;
// The windows the core may make surfaces on: both, from the start of the run until a pause
// releases them (core::pause, release_window) and again from its resume (attach).
bool g_window[2] = {false, false};
// The EGL surface made on each panel (EGL_NO_SURFACE: none), to find a surface's panel.
EGLSurface g_surface[2] = {EGL_NO_SURFACE, EGL_NO_SURFACE};
// The display clock is used (display_times: the device's event times are CLOCK_MONOTONIC).
bool g_clock = false;

int panel_of(EGLSurface s) {
  if (s == EGL_NO_SURFACE) return -1;
  return s == g_surface[0] ? 0 : s == g_surface[1] ? 1 : -1;
}
}  // namespace

namespace linux_platform {
void open(const kms::Ops& ops, const kms::Panel panels[2], int flip) {
  g_screens.open(ops, panels, flip);
  g_screens.set_ledger(&ledger::render());
  g_window[0] = g_window[1] = true;
  g_surface[0] = g_surface[1] = EGL_NO_SURFACE;
  g_clock = false;
}
void attach(void*) { g_window[0] = g_window[1] = true; }
kms::Screens& screens() { return g_screens; }
}  // namespace linux_platform

namespace platform {
bool has_window(int i) { return g_window[i]; }
// The panel's GBM surface in the config's format: the EGL_NATIVE_VISUAL_ID attribute is a GBM
// color format, and the surface must use it.
EGLSurface window_surface(int i, EGLDisplay display, EGLConfig config) {
  EGLint visual = 0;
  if (!eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &visual)) return EGL_NO_SURFACE;
  void* s = g_screens.surface(i, uint32_t(visual));
  if (s == nullptr) return EGL_NO_SURFACE;
  g_surface[i] = eglCreatePlatformWindowSurface(display, config, s, nullptr);
  return g_surface[i];
}
void release_window(int i) {
  g_screens.release(i);
  g_window[i] = false;
  g_surface[i] = EGL_NO_SURFACE;
}
bool swap(int i, EGLDisplay display, EGLSurface s) {
  bool swapped;
  {
    ledger::Scope scope(&ledger::render(), ledger::kEgl);
    swapped = eglSwapBuffers(display, s) == EGL_TRUE;
  }
  return swapped && g_screens.present(i);
}

// The display's clock on KMS (kms.h "The display clock"): each picture's present time is its page
// flip's event time; the compositor's timing is the panel's own - its last flip event, the mode's
// frame duration and blanking - and a queued picture's flip is held until its time. There is no
// compositor and no time of the GPU's completion here: those times are not supported, and the
// core's MEASURE gpu done and compositor lines name them as missing.
DisplayTimes display_times(const char*) {
  const int m = g_screens.monotonic();
  g_clock = m == 1;
  if (!g_clock) {
    LOG("display clock: refused: the DRM device's event times are not CLOCK_MONOTONIC "
        "(DRM_CAP_TIMESTAMP_MONOTONIC %s): presents shown as soon as they are ready, unmeasured",
        m == 0 ? "0, CLOCK_REALTIME" : strerror(-m));
    return DisplayTimes{false, false, false};
  }
  LOG("display clock: Linux KMS page-flip events (DRM_CAP_TIMESTAMP_MONOTONIC 1): present times "
      "yes; refresh and vblank from the panels' modes; queued by holding the flip; GPU completion "
      "and compositor times not available (no compositor, no fence times)");
  return DisplayTimes{true, true, true};
}
bool frame_times_on(EGLDisplay, EGLSurface s) { return g_clock && panel_of(s) >= 0; }
bool frame_time_supported(EGLDisplay, EGLSurface s, Stamp name) {
  return g_clock && panel_of(s) >= 0 && name == kDisplayPresentTime;
}
bool next_frame(EGLDisplay, EGLSurface s, uint64_t* id) {
  const int i = panel_of(s);
  if (!g_clock || i < 0) return false;
  *id = g_screens.next_frame(i);
  return true;
}
bool frame_times(EGLDisplay, EGLSurface s, uint64_t id, int n, const Stamp* names,
                 int64_t* times) {
  const int i = panel_of(s);
  if (!g_clock || i < 0) return false;
  for (int k = 0; k < n; ++k)
    if (names[k] != kDisplayPresentTime || !g_screens.shown_time(i, id, &times[k])) return false;
  return true;
}
bool compositor_timing(EGLDisplay, EGLSurface s, int64_t v[3]) {
  const int i = panel_of(s);
  return g_clock && i >= 0 && g_screens.timing(i, v);
}
bool present_at(EGLDisplay, EGLSurface s, int64_t t) {
  const int i = panel_of(s);
  return g_clock && i >= 0 && g_screens.present_at(i, t);
}
// --- The in-game menu's battery and brightness (app_core.h), from sysfs ----------------------
// The battery is a power_supply entry of type "Battery" with capacity 0..100; the panels are
// backlight entries with brightness 0..max_brightness.
namespace {
bool read_int(const char* path, int* v) {
  FILE* f = fopen(path, "r");
  if (f == nullptr) return false;
  const bool ok = fscanf(f, "%d", v) == 1;
  fclose(f);
  return ok;
}
// Calls f(dir) for each entry of `base` that is not hidden.
template <class F>
void each_entry(const char* base, F f) {
  DIR* d = opendir(base);
  if (d == nullptr) return;
  while (const struct dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char dir[512];
    snprintf(dir, sizeof dir, "%s/%s", base, e->d_name);
    f(dir);
  }
  closedir(d);
}
}  // namespace

int battery() {
  int percent = -1;
  each_entry("/sys/class/power_supply", [&](const char* dir) {
    char path[600], type[32] = "";
    snprintf(path, sizeof path, "%s/type", dir);
    if (FILE* f = fopen(path, "r")) {
      if (fgets(type, sizeof type, f) == nullptr) type[0] = '\0';
      fclose(f);
    }
    int v = 0;
    snprintf(path, sizeof path, "%s/capacity", dir);
    if (percent < 0 && strncmp(type, "Battery", 7) == 0 && read_int(path, &v) && v >= 0 && v <= 100)
      percent = v;
  });
  return percent;
}

int brightness() {
  int percent = -1;
  each_entry("/sys/class/backlight", [&](const char* dir) {
    char path[600];
    int now = 0, max = 0;
    snprintf(path, sizeof path, "%s/max_brightness", dir);
    if (percent >= 0 || !read_int(path, &max) || max <= 0) return;
    snprintf(path, sizeof path, "%s/brightness", dir);
    if (!read_int(path, &now)) return;
    // Rounded to the menu's step would lose what the player set elsewhere; the nearest percent.
    percent = int((long(now) * 100 + max / 2) / max);
    if (percent < 1) percent = 1;
    if (percent > 100) percent = 100;
  });
  return percent;
}

bool chooses_size() { return true; }

void set_brightness(int percent) {
  if (percent < 1) percent = 1;
  if (percent > 100) percent = 100;
  each_entry("/sys/class/backlight", [&](const char* dir) {
    char path[600];
    int max = 0;
    snprintf(path, sizeof path, "%s/max_brightness", dir);
    if (!read_int(path, &max) || max <= 0) return;
    snprintf(path, sizeof path, "%s/brightness", dir);
    FILE* f = fopen(path, "w");
    const int value = int((long(max) * percent + 50) / 100);
    const bool ok = f != nullptr && fprintf(f, "%d\n", value) > 0;
    if (f != nullptr) fclose(f);
    LOG("platform: %s set to %d (%d %%)%s", path, value, percent, ok ? "" : ": FAIL not written");
  });
}


}  // namespace platform
