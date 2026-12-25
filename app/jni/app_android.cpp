// The app's Android glue: what ties the portable core (app.cpp, app_core.h) to Android -
// Main.java's and Input.java's native methods (JNI), the native windows of Main.java's surfaces
// and the EGL window surfaces on them, the display's clock by
// EGL_ANDROID_get_frame_timestamps and EGL_ANDROID_presentation_time (on the Vulkan build the
// deadlines from the choreographer, vsync.h), and the log by liblog (app_log.h). The audio sink (audio.cpp), input (input.cpp) and the gyroscope (motion.cpp) are
// Android's behind their own headers.
#include <android/log.h>
#include <android/native_window_jni.h>
#include <EGL/egl.h>
#include <jni.h>
#include <stdarg.h>
#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_core.h"
#include "app_log.h"
#include "vsync.h"

// app_log.h on Android: one liblog line, tag "MSR", priority INFO. The line is formatted here
// and handed to liblog as "%s", which formats it again into its own buffer (a line longer than
// that buffer is cut there, as it was when the core called liblog itself).
void app_log(const char* fmt, ...) {
  char line[4096];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  __android_log_print(ANDROID_LOG_INFO, "MSR", "%s", line);
}

namespace {
// The windows Main.java's surfaces give (ANativeWindow_fromSurface), under g_present_mu once the
// render thread runs.
ANativeWindow* g_window[2];
std::atomic<int> g_battery{-1};
// The display clock's deadlines come from the choreographer's timelines (display_times, below).
bool g_vsync = false;
constexpr int kFirstVsyncMs = 200;  // how long a start waits for a callback (one every 16.7 ms)
}  // namespace

// app_core.h's windows: the native windows and EGL window surfaces on them.
namespace platform {
EGLDisplay egl_display() { return eglGetDisplay(EGL_DEFAULT_DISPLAY); }
// SurfaceFlinger takes the swapped buffer itself: nothing after eglSwapBuffers.
bool swap(int, EGLDisplay display, EGLSurface s) { return eglSwapBuffers(display, s) == EGL_TRUE; }
bool has_window(int i) { return g_window[i] != nullptr; }
EGLSurface window_surface(int i, EGLDisplay display, EGLConfig config) {
  // Back after release_window: the callbacks again, before the surface's timing is asked.
  if (g_vsync) vsync::start(kFirstVsyncMs);
  return eglCreateWindowSurface(display, config, g_window[i], nullptr);
}
void release_window(int i) {
  if (g_vsync) vsync::stop();
  if (g_window[i] != nullptr) ANativeWindow_release(g_window[i]);
  g_window[i] = nullptr;
}
// The in-game menu's battery: only Java reaches it on Android, so Main.java's poll brings it
// (menuStatus). No brightness: a window's brightness moves the bottom panel alone on the RG DS,
// and the backlights' files are the system's. The resolution is the APK's setting.
int battery() { return g_battery.load(); }
int brightness() { return -1; }
void set_brightness(int) {}
bool chooses_size() { return false; }
}  // namespace platform

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_menuStatus(JNIEnv*, jclass, jint battery) {
  g_battery.store(int(battery));
}

// app_core.h's display clock on Android: EGL_ANDROID_get_frame_timestamps and
// EGL_ANDROID_presentation_time, their entry points from eglGetProcAddress. Each call returns
// true where the extension's returns EGL_TRUE.
namespace {
using NextId = EGLBoolean (*)(EGLDisplay, EGLSurface, uint64_t*);
using FrameTimes = EGLBoolean (*)(EGLDisplay, EGLSurface, uint64_t, EGLint, const EGLint*,
                                  int64_t*);
using Supported = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint);
using Compositor = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, const EGLint*, int64_t*);
using PresentationTime = EGLBoolean (*)(EGLDisplay, EGLSurface, int64_t);
// The render thread's, set by display_times() at each run's start.
NextId g_next_id = nullptr;
FrameTimes g_frame_times = nullptr;
Supported g_supported = nullptr;
Compositor g_compositor = nullptr;
PresentationTime g_presentation_time = nullptr;
// Where EGL has no compositor timing (the Vulkan build): the deadlines and present times are the
// choreographer's (vsync.h), the refresh period the swapchain's (vkgl's own name).
using RefreshPeriod = EGLBoolean (*)(EGLDisplay, EGLSurface, int64_t*);
RefreshPeriod g_refresh = nullptr;

// Starts the callbacks and says what they give; false when they give nothing.
bool open_vsync() {
  vsync::Timeline t;
  if (!vsync::start(kFirstVsyncMs) || !vsync::latest(&t) || t.expected <= t.deadline) {
    vsync::stop();
    LOG("display clock: no frame timeline from the choreographer (AChoreographer_postVsyncCallback,"
        " API 33): no deadline to queue against");
    return false;
  }
  LOG("display clock: deadlines and present times from the app's choreographer (one vsync for both "
      "panels): %zu timelines, the first's present %.3f ms after its deadline; refresh period from "
      "the swapchain", t.count, double(t.expected - t.deadline) / 1e6);
  return true;
}
constexpr EGLint kTimestamps = 0x3430, kCompositeDeadline = 0x3431, kCompositeInterval = 0x3432,
                 kCompositeToPresent = 0x3433;
// platform::Stamp's tokens, in its order.
constexpr EGLint kStampToken[platform::kStamps] = {0x3435, 0x3436, 0x3437, 0x3439, 0x343A, 0x3438};
}  // namespace

namespace platform {
DisplayTimes display_times(const char* egl_ext) {
  g_next_id = nullptr, g_frame_times = nullptr, g_supported = nullptr;
  g_compositor = nullptr, g_presentation_time = nullptr;
  g_refresh = nullptr, g_vsync = false;
  bool usable =
      egl_ext != nullptr && strstr(egl_ext, "EGL_ANDROID_get_frame_timestamps") != nullptr;
  if (usable) {
    g_next_id = reinterpret_cast<NextId>(eglGetProcAddress("eglGetNextFrameIdANDROID"));
    g_frame_times = reinterpret_cast<FrameTimes>(eglGetProcAddress("eglGetFrameTimestampsANDROID"));
    g_supported = reinterpret_cast<Supported>(
        eglGetProcAddress("eglGetFrameTimestampSupportedANDROID"));
    g_compositor = reinterpret_cast<Compositor>(eglGetProcAddress("eglGetCompositorTimingANDROID"));
    usable = g_next_id != nullptr && g_frame_times != nullptr && g_supported != nullptr;
  }
  LOG("display clock: EGL_ANDROID_get_frame_timestamps %s", usable ? "yes" : "no");
  const bool pt = egl_ext != nullptr && strstr(egl_ext, "EGL_ANDROID_presentation_time") != nullptr;
  if (pt)
    g_presentation_time =
        reinterpret_cast<PresentationTime>(eglGetProcAddress("eglPresentationTimeANDROID"));
  // vkgl (VK_GOOGLE_display_timing) tells the times only after later presents.
  const bool late = egl_ext != nullptr && strstr(egl_ext, "EGL_VKGL_late_present_times") != nullptr;
  if (usable && g_compositor == nullptr && g_presentation_time != nullptr) {
    g_refresh =
        reinterpret_cast<RefreshPeriod>(eglGetProcAddress("eglGetRefreshCycleDurationVKGL"));
    g_vsync = g_refresh != nullptr && open_vsync();
  }
  return DisplayTimes{usable, g_compositor != nullptr || g_vsync, g_presentation_time != nullptr,
                      late};
}
bool frame_times_on(EGLDisplay display, EGLSurface s) {
  return eglSurfaceAttrib(display, s, kTimestamps, EGL_TRUE) == EGL_TRUE;
}
bool frame_time_supported(EGLDisplay display, EGLSurface s, Stamp name) {
  return g_supported(display, s, kStampToken[name]) == EGL_TRUE;
}
bool next_frame(EGLDisplay display, EGLSurface s, uint64_t* id) {
  return g_next_id(display, s, id) == EGL_TRUE;
}
bool frame_times(EGLDisplay display, EGLSurface s, uint64_t id, int n, const Stamp* names,
                 int64_t* times) {
  EGLint tokens[kStamps];
  for (int k = 0; k < n; ++k) tokens[k] = kStampToken[names[k]];
  return g_frame_times(display, s, id, n, tokens, times) == EGL_TRUE;
}
// eglGetCompositorTimingSupportedANDROID is not asked; a name the surface does not support makes
// the query fail ("If any error is generated the function will return EGL_FALSE").
bool compositor_timing(EGLDisplay display, EGLSurface s, int64_t v[3]) {
  if (g_vsync) {
    vsync::Timeline t;
    int64_t period = 0;
    if (!vsync::latest(&t) || t.expected <= t.deadline ||
        g_refresh(display, s, &period) != EGL_TRUE)
      return false;
    v[0] = t.deadline, v[1] = period, v[2] = t.expected - t.deadline;
    return true;
  }
  const EGLint names[3] = {kCompositeDeadline, kCompositeInterval, kCompositeToPresent};
  return g_compositor(display, s, 3, names, v) == EGL_TRUE;
}
bool present_at(EGLDisplay display, EGLSurface s, int64_t t) {
  return g_presentation_time(display, s, t) == EGL_TRUE;
}
}  // namespace platform

// Starts a run on the two surfaces and returns its number (0: none started). A new activity can
// be made before the last one's onDestroy (BACK during a run and an immediate am start; am start
// --activity-clear-task) - the last one is then on its way out, so its run is ended here ("ended:
// a newer activity started a run") and released, and the new run starts; that activity's own
// stop() later finds its number out of date and does nothing.
extern "C" JNIEXPORT jlong JNICALL Java_dev_msr_app_Main_start(
    JNIEnv* env, jclass, jobject top, jobject bottom, jint top_display, jint bottom_display,
    jstring files, jstring libs, jint frames,
    jint interval, jint warmup_s, jint measure_s, jint wait_ms, jint depthcheck, jint profile,
    jint audio, jint audio_hw, jint stretch,
    jstring image,
    jstring romfs,
    jstring save,
    jstring input,
    jstring fault,
    jint quiet_ms, jint skip, jint counter_on, jint place, jint lever, jint native_res,
    jstring state, jint gyro, jint gyro_sens, jint gyro_invert, jstring apk_romfs,
    jstring source_dir, jstring shared_save, jstring game_romfs, jstring language, jint interpolate, jint stop_frame,
    jint pica_stop_frame) {
  core::end_older_run();
  g_window[0] = ANativeWindow_fromSurface(env, top);
  g_window[1] = ANativeWindow_fromSurface(env, bottom);
  const jstring from[] = {files, libs, image, romfs, save, input, fault, state, apk_romfs,
                          source_dir, shared_save, game_romfs, language};
  constexpr int kStrings = sizeof from / sizeof from[0];
  const char* text[kStrings];
  for (int i = 0; i < kStrings; ++i) text[i] = env->GetStringUTFChars(from[i], nullptr);
  core::Start a = {};
  a.top_display = top_display, a.bottom_display = bottom_display;
  a.files = text[0], a.libs = text[1];
  a.frames = frames, a.interval = interval, a.warmup_s = warmup_s, a.measure_s = measure_s;
  a.wait_ms = wait_ms, a.depthcheck = depthcheck, a.profile = profile;
  a.audio = audio, a.audio_hw = audio_hw, a.stretch = stretch;
  a.image = text[2], a.romfs = text[3], a.save = text[4], a.input = text[5], a.fault = text[6];
  a.quiet_ms = quiet_ms, a.skip = skip, a.counter_on = counter_on, a.place = place;
  a.lever = lever, a.native_res = native_res;
  a.state = text[7];
  a.gyro = gyro, a.gyro_sens = gyro_sens, a.gyro_invert = gyro_invert;
  a.apk_romfs = text[8], a.source_dir = text[9], a.shared_save = text[10];
  a.game_romfs = text[11], a.language = text[12];
  a.interpolate = interpolate;
#ifdef MSR_VULKAN
  // The RG DS replay in #354 loaded 20 distinct linked pairs 46 times.
  // Bound startup work to recent pairs and keep the Linux reserve.
  a.preload = 1;
  a.preload_limit = 32;
  a.preload_reserve_mb = 400;
#endif
  a.stop_frame = stop_frame, a.pica_stop_frame = pica_stop_frame;
  const uint64_t id = core::start(a);
  for (int i = 0; i < kStrings; ++i) env->ReleaseStringUTFChars(from[i], text[i]);
  return jlong(id);
}

// Input.java's R3, on the UI thread: shows or hides the counter of new pictures a second; in a
// measurement run it stays hidden.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_counter(JNIEnv*, jclass) {
  core::counter();
}

// The newest line about a savestate (g_note) once, for Main.java to show a few seconds; null when
// there is none since the last call, or for a run that is not the current one.
extern "C" JNIEXPORT jstring JNICALL Java_dev_msr_app_Main_note(JNIEnv* env, jclass,
                                                                       jlong id) {
  const char* line = core::note(uint64_t(id));
  return line == nullptr ? nullptr : env->NewStringUTF(line);
}

// Whether run `id` is going on (Main.java: a new intent while it is is ignored).
extern "C" JNIEXPORT jboolean JNICALL Java_dev_msr_app_Main_running(JNIEnv*, jclass,
                                                                          jlong id) {
  return core::running(uint64_t(id)) ? 1 : 0;
}

// How run `id` ended, a line for the player (g_end_text); null while it goes on, or for a run
// that is not the current one.
extern "C" JNIEXPORT jstring JNICALL Java_dev_msr_app_Main_ended(JNIEnv* env, jclass,
                                                                        jlong id) {
  const char* line = core::ended(uint64_t(id));
  return line == nullptr ? nullptr : env->NewStringUTF(line);
}

// The activity has left the screen (paused, or a surface destroyed: Main.java, on the UI thread,
// before surfaceDestroyed returns). The window surfaces are destroyed and the windows released
// under g_present_mu - the render thread presents only while it holds it, and is current on them
// only then - and the run pauses at the top of its frame loop (park()). Returns once no thread
// touches either surface: at most the length of one present (two swaps).
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_pause(JNIEnv*, jclass, jlong id) {
  core::pause(uint64_t(id));
}

// The activity is back with both surfaces: new windows and window surfaces for them, and the run
// goes on (park()). Surfaces that cannot be made are logged; the run then fails its presents by
// name. The windows are taken on the core's present lock, once it has found the run paused
// (core::resume calls attach there).
namespace {
struct Surfaces {
  JNIEnv* env;
  jobject top, bottom;
};
void attach_windows(void* ctx) {
  const Surfaces& s = *static_cast<const Surfaces*>(ctx);
  g_window[0] = ANativeWindow_fromSurface(s.env, s.top);
  g_window[1] = ANativeWindow_fromSurface(s.env, s.bottom);
}
}  // namespace
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_resume(JNIEnv* env, jclass,
                                                                      jlong id, jobject top,
                                                                      jobject bottom) {
  Surfaces s = {env, top, bottom};
  core::resume(uint64_t(id), attach_windows, &s);
}

// The activity ends (Main.java's onDestroy, on the UI thread): run `id`, if it is still the
// current one, ends ("ended: the activity ended"; finish() ends the guest and the sink) and what
// it left is released (release_run()). An older run's number does nothing - a newer activity's
// start() has already ended and released it.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_stop(JNIEnv*, jclass, jlong id) {
  core::stop(uint64_t(id));
}
