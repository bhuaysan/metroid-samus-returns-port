// The stand-ins for EGL, GLES, the native window and the replay library under app/jni/app.cpp
// (tests/app/fake.h): every call succeeds, nothing is drawn; windows, EGL surfaces and
// contexts and replay sessions are counted from their creation to their release, so a test can
// see what a run leaves behind. GLES's prototypes are the system header's (the host's Mesa
// <GLES3/gl32.h>); EGL's are tests/app/fake/EGL/egl.h.
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <sched.h>
#include <spawn.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include <android/native_window_jni.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "app_core.h"
#include "app_log.h"
#include "fake.h"
#include "fshader.h"
#include "glcompat.h"
#include "pairlink.h"
#include "profile.h"
#include "replay.h"
#include "targets.h"

void app_log(const char* fmt, ...) {
  char line[4096];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  __android_log_print(ANDROID_LOG_INFO, "MSR", "%s", line);
}

struct ANativeWindow {
  int refs = 0;
};
struct Session {
  uint32_t frames = 0;
  uint32_t first = 0; // the frame a session from a state started at
// Whether session_leave_out_draws() was called: the draw stops this session has
// left out, the first line of each kind (fake::draw_stop_at's, the test hook's); the hook's
// frame (0: none) and whether its draw has come.
  bool leave = false;
  uint32_t left_out = 0, kinds = 0;
  char kind[8][160] = {};
  uint32_t force = 0;
  bool forced = false;
};

namespace {
// Which windows and surfaces exist and which surface each thread has current, so a test
// sees a misuse: a surface made on a released window, a present on a destroyed surface, a surface
// destroyed while a thread has it current (the pause's rule, app.cpp g_present_mu).
std::mutex g_egl_mu;
std::set<ANativeWindow*> g_live_windows;
std::set<EGLSurface> g_live_surfaces;
std::map<EGLSurface, int> g_current; // surface -> threads that have it current
thread_local EGLSurface t_current = EGL_NO_SURFACE;
std::atomic<int> g_misuse{0};
std::atomic<bool> g_no_surfaceless{false};
std::atomic<bool> g_gles_lacking{false}; // glcompat::prepare fails
std::atomic<int> g_depth_check_ms{0};
std::atomic<int> g_windows{0}, g_surfaces{0}, g_contexts{0}, g_sessions{0}, g_frames{0};
std::atomic<bool> g_session_fails{false};
// Whether session_save() fails (fake::renderer_save_fails), and the files it wrote; the line
// session_line() gives after a failed save or open.
std::atomic<bool> g_save_fails{false};
std::atomic<int> g_renderer_saves{0};
const char* g_session_why = "pica: fake session";
// GL's error flag (one context), GL_EXT_disjoint_timer_query's mode (fake::timer) and
// how long each eglSwapBuffers takes (fake::swap_ms).
std::atomic<GLenum> g_error{GL_NO_ERROR};
std::atomic<int> g_timer{0}, g_swap_ms{0}, g_swaps{0};
// Frames replayed at the last swap, and the most replayed between two swaps that
// followed different frames (the frames one present stands for).
std::atomic<int> g_frames_at_swap{0}, g_most_between{0}, g_frame_ms{0}, g_stop_at{-1};
// Fake::draw_stop_at: frames whose draw stops, each with its kind; frame -1: free.
struct DrawStop {
  std::atomic<int> frame{-1}, kind{0};
};
DrawStop g_draw_stops[8];
// The size eglQuerySurface gives every window surface (fake::surface_size).
std::atomic<int> g_surface_w{640}, g_surface_h{480};
// Which replayed frames a swap followed (by session_frame calls at the swap).
constexpr int kShownFrames = 4096;
// Every how many frames the screens change (session_screen_changes), from the first.
std::atomic<int> g_change_every{1};
std::atomic<int> g_pause_from{0}, g_pause_len{0}; // fake::screen_pause
std::atomic<int> g_bottom_every{1}; // fake::bottom_change_every
std::atomic<bool> g_shown[kShownFrames];
// A display for EGL_ANDROID_get_frame_timestamps (fake::frame_timestamps): it refreshes
// every kRefresh ns of CLOCK_MONOTONIC from 0, and shows a swapped frame at the first refresh after
// its swap. Per surface (under g_egl_mu): whether collection is on, and per frame id (from 1)
// the refresh it is shown at.
constexpr int64_t kRefresh = 16666667;
std::atomic<int> g_frame_timestamps{0};
// Fake::display_hold: until this CLOCK_MONOTONIC time no swapped frame is shown.
std::atomic<int64_t> g_hold_until{0};
// Fake::display_hold_screen: the Java surface whose windows the hold is for;
// null: every surface.
std::atomic<const void*> g_hold_surface{nullptr};
// The Java surface each window was made from (under g_egl_mu).
std::map<const void*, const void*> g_window_surface;
// The host platform's attached windows (platform::has_window/window_surface/release_window).
ANativeWindow* g_platform_window[2] = {nullptr, nullptr};
// Fake::nice_default: what getpriority reads for a thread nobody set.
std::atomic<int> g_nice_default{0};
struct FakeTimes {
  bool on = false;
  std::vector<int64_t> shown; // [id - 1]
  std::vector<int64_t> done; // completion, [id - 1]
  std::vector<int64_t> composed; // latch, [id - 1]
  int64_t requested = 0; // eglPresentationTimeANDROID for the next swap
  int given = 0; // the frames swapped with a presentation time
};
// Fake::present_queue: EGL_ANDROID_presentation_time and the compositor's timing. A
// composition starts kLatency before each refresh; a swapped frame is shown at the first refresh
// whose composition starts at or after the swap and that is at or after its presentation time.
// Every presentation time given, in order (g_requested, under g_egl_mu).
constexpr int64_t kLatency = 8000000;
std::atomic<int> g_present_queue{0};
std::atomic<int> g_names_asked{0}; // fake::timestamp_names_asked
std::vector<int64_t> g_requested;
std::vector<int64_t> g_leads; // each swap's presentation time less the swap's time (under g_egl_mu)
// Each frame's rendering completes this many ms after its
// swap; -1: EGL_RENDERING_COMPLETE_TIME_ANDROID not supported.
std::atomic<int> g_render_done{-1};
std::atomic<int> g_first_top_w{0}, g_top_textures{0}; // fake::first_top_width
// The compositor's times; 0: not supported.
std::atomic<int> g_compositor{0};
std::map<EGLSurface, FakeTimes> g_times;
// Fake::egl_ext_call: every call of the two extensions' entry points and of
// eglSurfaceAttrib, in order (under g_egl_mu): "P <name>" a lookup by eglGetProcAddress; with the
// surface's number (in the order the surfaces first appear here) "A <s> <attribute>",
// "S <s> <name>" (supported), "C <s> <names...>" (compositor timing), "N <s>" (next frame id),
// "F <s> <names...>" (frame timestamps), "T <s>" (presentation time); names in hex.
std::vector<std::string> g_ext_calls;
std::vector<EGLSurface> g_ext_surfaces;
void ext_call(char kind, EGLSurface s, const EGLint* names, int n) { // under g_egl_mu
  int k = 0;
  while (k < int(g_ext_surfaces.size()) && g_ext_surfaces[k] != s) ++k;
  if (k == int(g_ext_surfaces.size())) g_ext_surfaces.push_back(s);
  char line[160];
  int at = snprintf(line, sizeof line, "%c %d", kind, k);
  for (int i = 0; i < n && at < int(sizeof line) - 12; ++i)
    at += snprintf(line + at, sizeof line - size_t(at), " %x", unsigned(names[i]));
  g_ext_calls.emplace_back(line);
}
int64_t mono_ns() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
int g_display, g_context;
// fake::configs: the configs eglChooseConfig returns, in its order, as R, G, B,
// A and the native visual (an Android buffer format), in that order: 10/10/10/2 first.
struct FakeConfig {
  EGLint r, g, b, a, visual;
};
FakeConfig g_configs[3] = {{10, 10, 10, 2, 43}, {8, 8, 8, 8, 1}, {8, 8, 8, 0, 2}};
std::atomic<int> g_config_count{3}, g_config_first{0};
std::atomic<const void*> g_window_config{nullptr};
// Fake setpriority and getpriority: nice values per thread or process, and every call.
std::mutex g_nice_mu;
std::map<int, int> g_nice;
std::vector<std::pair<int, int>> g_nice_calls;
// The blit's fragment shader text (render thread only; read by the test after the run).
const char* g_fragment = nullptr;
GLenum g_shader_kind[8];
} // namespace

namespace fake {
void configs(int n, int first) {
  g_config_first.store(first);
  g_config_count.store(n);
}
int window_config() {
  const void* c = g_window_config.load();
  for (int i = 0; i < 3; ++i)
    if (c == &g_configs[i]) return i;
  return -1;
}
int windows_live() { return g_windows.load(); }
int egl_surfaces_live() { return g_surfaces.load(); }
int egl_contexts_live() { return g_contexts.load(); }
int sessions_live() { return g_sessions.load(); }
int frames_replayed() { return g_frames.load(); }
void session_fails(bool fails) { g_session_fails.store(fails); }
void renderer_save_fails(bool fails) { g_save_fails.store(fails); }
int renderer_saves() { return g_renderer_saves.load(); }
int egl_misuse() { return g_misuse.load(); }
void no_surfaceless(bool none) { g_no_surfaceless.store(none); }
void gles_lacking(bool lacking) { g_gles_lacking.store(lacking); }
void depth_check_ms(int ms) { g_depth_check_ms.store(ms); }
void timer(int mode) { g_timer.store(mode); }
void swap_ms(int ms) { g_swap_ms.store(ms); }
int swaps() { return g_swaps.load(); }
int frames_at_last_swap() { return g_frames_at_swap.load(); }
void frame_ms(int ms) { g_frame_ms.store(ms); }
void surface_size(int w, int h) { g_surface_w.store(w), g_surface_h.store(h); }
int most_frames_per_present() { return g_most_between.load(); }
bool frame_shown(int n) { return n >= 0 && n < kShownFrames && g_shown[n].load(); }
void screen_change_every(int n) { g_change_every.store(n); }
void bottom_change_every(int m) { g_bottom_every.store(m); }
void screen_pause(int from, int len) { g_pause_from.store(from), g_pause_len.store(len); }
void stop_at_frame(int n) { g_stop_at.store(n); }
void draw_stop_at(int n, int kind) {
  for (auto& d : g_draw_stops)
    if (d.frame.load() < 0) {
      d.kind.store(kind);
      d.frame.store(n);
      return;
    }
}
void draw_stops_clear() {
  for (auto& d : g_draw_stops) d.frame.store(-1);
}
void frame_timestamps(int mode) { g_frame_timestamps.store(mode); }
void display_hold(int ms) {
  g_hold_surface.store(nullptr);
  g_hold_until.store(mono_ns() + int64_t(ms) * 1000000);
}
void display_hold_screen(const void* surface, int ms) {
  g_hold_surface.store(surface);
  g_hold_until.store(mono_ns() + int64_t(ms) * 1000000);
}
void nice_default(int value) { g_nice_default.store(value); }
void present_queue(int mode) { g_present_queue.store(mode); }
int timestamp_names_asked() { return g_names_asked.load(); }
int egl_ext_calls() {
  std::lock_guard<std::mutex> l(g_egl_mu);
  return int(g_ext_calls.size());
}
bool egl_ext_call(int k, char* out, size_t n) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  if (k < 0 || k >= int(g_ext_calls.size())) return false;
  snprintf(out, n, "%s", g_ext_calls[size_t(k)].c_str());
  return true;
}
void render_done(int ms) { g_render_done.store(ms); }
void first_top_width(int w) { g_first_top_w.store(w), g_top_textures.store(0); }
void compositor(int mode) { g_compositor.store(mode); }
int presentation_times(int64_t* out, int max) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  const int n = int(g_requested.size());
  for (int i = 0; i < n && i < max; ++i) out[i] = g_requested[i];
  return n;
}
int queue_leads_below(int64_t ns) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  int n = 0;
  for (const int64_t lead : g_leads) n += lead < ns;
  return n;
}
// The nice values app.cpp set (fake setpriority below), in order.
const char* blit_fragment() { return g_fragment; }
int nice_calls(int* who, int* value, int max) {
  std::lock_guard<std::mutex> l(g_nice_mu);
  const int n = int(g_nice_calls.size());
  for (int i = 0; i < n && i < max; ++i) who[i] = g_nice_calls[i].first, value[i] = g_nice_calls[i].second;
  return n;
}
} // namespace fake

// The scheduling calls app.cpp makes (wake_nice), stood in for: the host user may not
// lower a nice value (RLIMIT_NICE 0), and the test must not change its own. Each thread or process
// starts at 0; a set one reads back as set.
extern "C" int setpriority(__priority_which_t which, id_t who, int prio) {
  std::lock_guard<std::mutex> l(g_nice_mu);
  if (which != PRIO_PROCESS) {
    errno = EINVAL;
    return -1;
  }
  g_nice[int(who)] = prio;
  g_nice_calls.emplace_back(int(who), prio);
  return 0;
}
// The affinity calls app.cpp makes (run_cores), stood in for like the nice values:
// The host's cores are not four fixed cores. Each thread or process may run on cores 0-3 until set;
// pid 0 is the calling thread. affinity_calls returns them as (thread or process, mask bits).
std::mutex g_aff_mu;
std::map<int, unsigned> g_aff;
std::vector<std::pair<int, unsigned>> g_aff_calls;
// Fake::affinity_default: the mask a thread or process nobody set has.
std::atomic<unsigned> g_aff_default{0xfu};
extern "C" int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t* set) {
  std::lock_guard<std::mutex> l(g_aff_mu);
  unsigned bits = 0;
  for (int c = 0; c < 32; ++c)
    if (CPU_ISSET_S(c, size, set)) bits |= 1u << c;
  if (bits == 0) {
    errno = EINVAL;
    return -1;
  }
  const int who = pid == 0 ? int(gettid()) : int(pid);
  g_aff[who] = bits;
  g_aff_calls.emplace_back(who, bits);
  return 0;
}
extern "C" int sched_getaffinity(pid_t pid, size_t size, cpu_set_t* set) {
  std::lock_guard<std::mutex> l(g_aff_mu);
  const auto it = g_aff.find(pid == 0 ? int(gettid()) : int(pid));
  const unsigned bits = it != g_aff.end() ? it->second : g_aff_default.load();
  CPU_ZERO_S(size, set);
  for (int c = 0; c < 32; ++c)
    if (bits & (1u << c)) CPU_SET_S(c, size, set);
  return 0;
}
namespace fake {
int affinity_calls(int* who, unsigned* bits, int max) {
  std::lock_guard<std::mutex> l(g_aff_mu);
  const int n = int(g_aff_calls.size());
  for (int i = 0; i < n && i < max; ++i) who[i] = g_aff_calls[i].first, bits[i] = g_aff_calls[i].second;
  return n;
}
unsigned affinity_of(int who) {
  std::lock_guard<std::mutex> l(g_aff_mu);
  const auto it = g_aff.find(who);
  return it != g_aff.end() ? it->second : g_aff_default.load();
}
void affinity_default(unsigned bits) { g_aff_default.store(bits); }
} // namespace fake
// Posix_spawn passes through to the C library's, and records how many nice
// values and masks app.cpp had set when it was called (fake::at_spawn), so that a test sees
// whether the render thread's were set before the guest was spawned.
std::atomic<int> g_spawn_nice{-1}, g_spawn_aff{-1};
extern "C" int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* actions,
                           const posix_spawnattr_t* attr, char* const argv[], char* const envp[]) {
  {
    std::lock_guard<std::mutex> l(g_nice_mu);
    g_spawn_nice.store(int(g_nice_calls.size()));
  }
  {
    std::lock_guard<std::mutex> l(g_aff_mu);
    g_spawn_aff.store(int(g_aff_calls.size()));
  }
  using Spawn = int (*)(pid_t*, const char*, const posix_spawn_file_actions_t*,
                        const posix_spawnattr_t*, char* const[], char* const[]);
  static const Spawn real = reinterpret_cast<Spawn>(dlsym(RTLD_NEXT, "posix_spawn"));
  if (real == nullptr) return ENOSYS;
  return real(pid, path, actions, attr, argv, envp);
}
namespace fake {
void at_spawn(int* nice_calls, int* affinity_calls) {
  *nice_calls = g_spawn_nice.load(), *affinity_calls = g_spawn_aff.load();
}
} // namespace fake
extern "C" int getpriority(__priority_which_t which, id_t who) {
  std::lock_guard<std::mutex> l(g_nice_mu);
  if (which != PRIO_PROCESS) {
    errno = EINVAL;
    return -1;
  }
  const auto it = g_nice.find(int(who));
  return it != g_nice.end() ? it->second : g_nice_default.load();
}

// --- the native window ----------------------------------------------------------------------
ANativeWindow* ANativeWindow_fromSurface(JNIEnv*, jobject surface) {
  ANativeWindow* w = new ANativeWindow;
  w->refs = 1;
  ++g_windows;
  std::lock_guard<std::mutex> l(g_egl_mu);
  g_live_windows.insert(w);
  g_window_surface[w] = surface; // check
  return w;
}
void ANativeWindow_release(ANativeWindow* w) {
  if (w == nullptr) return;
  if (--w->refs == 0) {
    --g_windows;
    std::lock_guard<std::mutex> l(g_egl_mu);
    g_live_windows.erase(w);
    delete w;
  }
}

namespace fake {
void attach_windows(const void* top, const void* bottom) {
  ANativeWindow* t = ANativeWindow_fromSurface(
      nullptr, reinterpret_cast<jobject>(const_cast<void*>(top)));
  ANativeWindow* b = ANativeWindow_fromSurface(
      nullptr, reinterpret_cast<jobject>(const_cast<void*>(bottom)));
  std::lock_guard<std::mutex> l(g_egl_mu);
  g_platform_window[0] = t;
  g_platform_window[1] = b;
}
} // namespace fake

// --- EGL ------------------------------------------------------------------------------------
EGLDisplay eglGetDisplay(EGLNativeDisplayType) { return &g_display; }
EGLBoolean eglInitialize(EGLDisplay, EGLint*, EGLint*) { return EGL_TRUE; }
EGLBoolean eglChooseConfig(EGLDisplay, const EGLint*, EGLConfig* configs, EGLint max, EGLint* n) {
  *n = 0;
  for (int i = g_config_first.load(); i < g_config_count.load() && *n < max; ++i)
    configs[(*n)++] = &g_configs[i];
  return EGL_TRUE;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay, EGLConfig config, EGLint attribute, EGLint* value) {
  const FakeConfig* c = static_cast<const FakeConfig*>(config);
  switch (attribute) {
    case EGL_RED_SIZE: *value = c->r; return EGL_TRUE;
    case EGL_GREEN_SIZE: *value = c->g; return EGL_TRUE;
    case EGL_BLUE_SIZE: *value = c->b; return EGL_TRUE;
    case EGL_ALPHA_SIZE: *value = c->a; return EGL_TRUE;
    case EGL_NATIVE_VISUAL_ID: *value = c->visual; return EGL_TRUE;
    default: return EGL_FALSE;
  }
}
EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint*) {
  ++g_contexts;
  return &g_context;
}
EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig config, EGLNativeWindowType win,
                                  const EGLint*) {
  if (win == nullptr) return EGL_NO_SURFACE;
  g_window_config.store(config);
  std::lock_guard<std::mutex> l(g_egl_mu);
  if (g_live_windows.count(win) == 0) {
    ++g_misuse;
    return EGL_NO_SURFACE;
  }
  ++g_surfaces;
  g_live_surfaces.insert(win);
  g_times[win] = FakeTimes(); // a new surface's frames start at 1
  return win; // a distinct, non-null handle per window
}
EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface draw, EGLSurface, EGLContext ctx) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  if (draw != EGL_NO_SURFACE && g_live_surfaces.count(draw) == 0) {
    ++g_misuse;
    return EGL_FALSE;
  }
  if (draw == EGL_NO_SURFACE && ctx != EGL_NO_CONTEXT && g_no_surfaceless.load()) return EGL_FALSE;
  if (t_current != EGL_NO_SURFACE && --g_current[t_current] == 0) g_current.erase(t_current);
  t_current = draw;
  if (draw != EGL_NO_SURFACE) ++g_current[draw];
  return EGL_TRUE;
}
const char* eglQueryString(EGLDisplay, EGLint name) {
  if (name != EGL_EXTENSIONS) return nullptr;
  if (g_frame_timestamps.load() != 0 && g_present_queue.load() != 0)
    return "EGL_KHR_fence_sync EGL_KHR_surfaceless_context EGL_ANDROID_get_frame_timestamps "
           "EGL_ANDROID_presentation_time";
  if (g_frame_timestamps.load() != 0)
    return "EGL_KHR_fence_sync EGL_KHR_surfaceless_context EGL_ANDROID_get_frame_timestamps";
  return g_no_surfaceless.load() ? "EGL_KHR_fence_sync" : "EGL_KHR_fence_sync EGL_KHR_surfaceless_context";
}
EGLint eglGetError(void) { return EGL_SUCCESS; }
EGLBoolean eglQuerySurface(EGLDisplay, EGLSurface, EGLint attribute, EGLint* value) {
  *value = attribute == EGL_WIDTH ? g_surface_w.load() : g_surface_h.load();
  return EGL_TRUE;
}
EGLBoolean eglSwapInterval(EGLDisplay, EGLint) { return EGL_TRUE; }
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface s) {
  ++g_swaps;
  if (const int f = g_frames.load(); f >= 0 && f < kShownFrames) g_shown[f].store(true);
  if (const int f = g_frames.load(), last = g_frames_at_swap.exchange(f); f != last &&
                                                                         f - last > g_most_between)
    g_most_between.store(f - last);
  if (const int ms = g_swap_ms.load(); ms > 0) { // a swap that waits (a refresh)
    struct timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
    nanosleep(&t, nullptr);
  }
  std::lock_guard<std::mutex> l(g_egl_mu);
  if (g_live_surfaces.count(s) == 0 || s != t_current) {
    ++g_misuse;
    return EGL_FALSE;
  }
// Shown at the first refresh after the swap; with fake::frame_timestamps(2) frames 3
// and 4, 7 and 8, ... (by id) 16 refreshes later.
  const int64_t now = mono_ns();
  FakeTimes& times = g_times[s];
  std::vector<int64_t>& shown = times.shown;
// With fake::render_done, a frame is shown no earlier than its rendering
// completes: the refreshes below count from its completion instead of its swap.
  const int64_t ready = now + std::max(0, g_render_done.load()) * int64_t(1000000);
  times.done.push_back(ready);
// With mode 3 every frame of even id is shown 16 refreshes later.
  const bool late = (g_frame_timestamps.load() == 2 && shown.size() / 2 % 2 == 1) ||
                    (g_frame_timestamps.load() == 3 && shown.size() % 2 == 1); // id - 1
  if (g_present_queue.load() != 0) {
    int64_t v = ((ready + kLatency) / kRefresh + 1) * kRefresh;
    const int mode = g_present_queue.load(); // 2 ignores, 3 one refresh late
    if (mode != 2 && times.requested > v)
      v = ((times.requested + kRefresh - 1) / kRefresh) * kRefresh;
    times.composed.push_back(v - kLatency); // latched and composed then
    if (mode == 3) v += kRefresh;
    if (mode == 5 && (shown.size() + 1) % 20 == 0) v += 2 * kRefresh;
    if (times.requested != 0 && mode == 6) { // early, late, early
      const int k = ++times.given % 10;
      if (k == 9 || k == 1) v -= kRefresh;
      else if (k == 0) v += kRefresh;
    }
    if (g_compositor.load() == 3) v += kRefresh; // its GPU composition misses the refresh
    if (times.requested != 0) g_leads.push_back(times.requested - now);
    times.requested = 0;
    shown.push_back(v);
  } else {
    shown.push_back((ready / kRefresh + 1 + (late ? 16 : 0)) * kRefresh);
    times.composed.push_back(shown.back() - kLatency);
  }
// A display that holds its pictures shows the last one swapped in the hold at the
// first refresh after it; a frame held and then replaced by a newer one is never shown, and
// its present time stays pending.
  const void* only = g_hold_surface.load(); // one screen's surface only
  if (const int64_t hold = g_hold_until.load();
      hold > now && (only == nullptr || g_window_surface[s] == only)) {
    const int64_t at = (hold / kRefresh + 1) * kRefresh;
    if (shown.size() >= 2 && shown[shown.size() - 2] == at) shown[shown.size() - 2] = INT64_MAX;
    shown.back() = std::max(shown.back(), at);
  }
  return EGL_TRUE;
}
EGLBoolean eglSurfaceAttrib(EGLDisplay, EGLSurface s, EGLint attribute, EGLint value) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  if (g_live_surfaces.count(s) == 0) ++g_misuse;
  ext_call('A', s, &attribute, 1);
  if (attribute == 0x3430) g_times[s].on = value == EGL_TRUE; // EGL_TIMESTAMPS_ANDROID
  return EGL_TRUE;
}
// EGL_ANDROID_get_frame_timestamps over the fake display (the fake entry points; only
// EGL_DISPLAY_PRESENT_TIME_ANDROID 0x343A is supported, and EGL_RENDERING_COMPLETE_TIME_ANDROID
// 0x3435 with fake::render_done).
namespace {
EGLBoolean fake_next_frame_id(EGLDisplay, EGLSurface s, uint64_t* id) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  ext_call('N', s, nullptr, 0);
  if (g_live_surfaces.count(s) == 0) {
    ++g_misuse;
    return EGL_FALSE;
  }
  *id = g_times[s].shown.size() + 1;
  return EGL_TRUE;
}
EGLBoolean fake_frame_timestamps(EGLDisplay, EGLSurface s, uint64_t id, EGLint n,
                                 const EGLint* names, int64_t* values) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  ext_call('F', s, names, int(n));
  if (g_live_surfaces.count(s) == 0) {
    ++g_misuse;
    return EGL_FALSE;
  }
  const FakeTimes& t = g_times[s];
  if (!t.on || id == 0 || id > t.shown.size()) return EGL_FALSE;
  for (EGLint i = 0; i < n; ++i) {
    if (names[i] != 0x343A) ++g_names_asked;
    if (names[i] == 0x3435 && g_render_done.load() >= 0) {
      values[i] = t.done[id - 1] <= mono_ns() ? t.done[id - 1] : -2;
      continue;
    }
    if (names[i] >= 0x3436 && names[i] <= 0x3439 && g_compositor.load() != 0) {
      const int mode = g_compositor.load();
      int64_t v = t.composed[id - 1];
      if (names[i] == 0x3439)
        v = mode == 1 ? 0 : v + (mode == 2 ? 2000000 : kLatency + 5000000);
      values[i] = v <= mono_ns() ? v : -2;
      continue;
    }
    if (names[i] != 0x343A) return EGL_FALSE;
    values[i] = t.shown[id - 1] <= mono_ns() ? t.shown[id - 1] : -2; // PENDING until shown
  }
  return EGL_TRUE;
}
EGLBoolean fake_timestamp_supported(EGLDisplay, EGLSurface s, EGLint name) {
  {
    std::lock_guard<std::mutex> l(g_egl_mu);
    ext_call('S', s, &name, 1);
  }
  if (name != 0x343A) ++g_names_asked;
  return name == 0x343A || (name == 0x3435 && g_render_done.load() >= 0) ||
                 (name >= 0x3436 && name <= 0x3439 && g_compositor.load() != 0)
             ? EGL_TRUE
             : EGL_FALSE;
}
// Deadline (0x3431), interval (0x3432), composite to present (0x3433).
EGLBoolean fake_compositor_timing(EGLDisplay, EGLSurface s, EGLint n, const EGLint* names,
                                  int64_t* values) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  ext_call('C', s, names, int(n));
  if (g_live_surfaces.count(s) == 0) {
    ++g_misuse;
    return EGL_FALSE;
  }
  if (g_present_queue.load() == 4) return EGL_FALSE; // the query fails
  const int64_t now = mono_ns();
  for (EGLint i = 0; i < n; ++i) {
    if (names[i] == 0x3431) values[i] = ((now + kLatency) / kRefresh + 1) * kRefresh - kLatency;
    else if (names[i] == 0x3432) values[i] = kRefresh;
    else if (names[i] == 0x3433) values[i] = kLatency;
    else return EGL_FALSE;
  }
  return EGL_TRUE;
}
EGLBoolean fake_presentation_time(EGLDisplay, EGLSurface s, int64_t t) {
  std::lock_guard<std::mutex> l(g_egl_mu);
  ext_call('T', s, nullptr, 0);
  if (g_live_surfaces.count(s) == 0) {
    ++g_misuse;
    return EGL_FALSE;
  }
  g_times[s].requested = t;
  g_requested.push_back(t);
  return EGL_TRUE;
}
} // namespace
// GL_EXT_disjoint_timer_query's entry points, with fake::timer(1) or (2): the queries
// give no results (never available); with (2) the begin sets GL_INVALID_OPERATION, as a driver
// may on a context current on no surface.
namespace {
void GL_APIENTRY fake_gen_queries(GLsizei n, GLuint* ids) {
  for (GLsizei i = 0; i < n; ++i) ids[i] = GLuint(100 + i);
}
void GL_APIENTRY fake_begin_query(GLenum, GLuint) {
  if (g_timer.load() == 2) g_error.store(GL_INVALID_OPERATION);
}
void GL_APIENTRY fake_end_query(GLenum) {}
void GL_APIENTRY fake_query_uiv(GLuint, GLenum, GLuint* v) { *v = 0; }
void GL_APIENTRY fake_query_u64v(GLuint, GLenum, uint64_t* v) { *v = 0; }
} // namespace
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name) {
  using F = __eglMustCastToProperFunctionPointerType;
  if (strncmp(name, "egl", 3) == 0 && strstr(name, "ANDROID") != nullptr) {
    std::lock_guard<std::mutex> l(g_egl_mu);
    g_ext_calls.push_back(std::string("P ") + name);
  }
  if (g_frame_timestamps.load() != 0) {
    if (strcmp(name, "eglGetNextFrameIdANDROID") == 0) return reinterpret_cast<F>(fake_next_frame_id);
    if (strcmp(name, "eglGetFrameTimestampsANDROID") == 0)
      return reinterpret_cast<F>(fake_frame_timestamps);
    if (strcmp(name, "eglGetFrameTimestampSupportedANDROID") == 0)
      return reinterpret_cast<F>(fake_timestamp_supported);
    if (g_present_queue.load() != 0 && strcmp(name, "eglGetCompositorTimingANDROID") == 0)
      return reinterpret_cast<F>(fake_compositor_timing);
    if (g_present_queue.load() != 0 && strcmp(name, "eglPresentationTimeANDROID") == 0)
      return reinterpret_cast<F>(fake_presentation_time);
  }
  if (g_timer.load() == 0) return nullptr;
  if (strcmp(name, "glGenQueriesEXT") == 0) return reinterpret_cast<F>(fake_gen_queries);
  if (strcmp(name, "glBeginQueryEXT") == 0) return reinterpret_cast<F>(fake_begin_query);
  if (strcmp(name, "glEndQueryEXT") == 0) return reinterpret_cast<F>(fake_end_query);
  if (strcmp(name, "glGetQueryObjectuivEXT") == 0) return reinterpret_cast<F>(fake_query_uiv);
  if (strcmp(name, "glGetQueryObjectui64vEXT") == 0) return reinterpret_cast<F>(fake_query_u64v);
  return nullptr;
}
EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface s) {
  if (s == EGL_NO_SURFACE) return EGL_TRUE;
  std::lock_guard<std::mutex> l(g_egl_mu);
  if (g_live_surfaces.erase(s) == 0 || g_current.count(s) != 0) ++g_misuse;
  --g_surfaces;
  return EGL_TRUE;
}
EGLBoolean eglDestroyContext(EGLDisplay, EGLContext c) {
  if (c != EGL_NO_CONTEXT) --g_contexts;
  return EGL_TRUE;
}
EGLBoolean eglReleaseThread(void) { return EGL_TRUE; }

// --- GLES: what app.cpp calls ------------------------------------------------------------------
GLuint GL_APIENTRY glCreateShader(GLenum kind) {
  static GLuint next = 0;
  const GLuint s = 1 + next++ % 7;
  g_shader_kind[s] = kind;
  return s;
}
void GL_APIENTRY glShaderSource(GLuint s, GLsizei, const GLchar* const* text, const GLint*) {
  if (s < 8 && g_shader_kind[s] == GL_FRAGMENT_SHADER) g_fragment = text[0];
}
void GL_APIENTRY glCompileShader(GLuint) {}
void GL_APIENTRY glGetShaderiv(GLuint, GLenum, GLint* params) { *params = GL_TRUE; }
void GL_APIENTRY glDeleteShader(GLuint) {}
const GLubyte* GL_APIENTRY glGetString(GLenum name) {
  if (name == GL_EXTENSIONS && g_timer.load() != 0)
    return reinterpret_cast<const GLubyte*>("fake GL_EXT_disjoint_timer_query");
  return reinterpret_cast<const GLubyte*>("fake");
}
void GL_APIENTRY glBindFramebuffer(GLenum, GLuint) {}
// The scissor test, for R3's counter: clears made while it is on are counted.
std::atomic<bool> g_scissor{false};
std::atomic<int> g_scissor_clears{0};
void GL_APIENTRY glEnable(GLenum cap) {
  if (cap == GL_SCISSOR_TEST) g_scissor.store(true);
}
void GL_APIENTRY glDisable(GLenum cap) {
  if (cap == GL_SCISSOR_TEST) g_scissor.store(false);
}
void GL_APIENTRY glScissor(GLint, GLint, GLsizei, GLsizei) {}
void GL_APIENTRY glColorMask(GLboolean, GLboolean, GLboolean, GLboolean) {}
void GL_APIENTRY glViewport(GLint, GLint, GLsizei, GLsizei) {}
void GL_APIENTRY glClearColor(GLfloat, GLfloat, GLfloat, GLfloat) {}
void GL_APIENTRY glClear(GLbitfield) {
  if (g_scissor.load()) ++g_scissor_clears;
}
namespace fake {
int scissor_clears() { return g_scissor_clears.load(); }
} // namespace fake
void GL_APIENTRY glActiveTexture(GLenum) {}
void GL_APIENTRY glBindTexture(GLenum, GLuint) {}
void GL_APIENTRY glBindSampler(GLuint, GLuint) {}
void GL_APIENTRY glGenSamplers(GLsizei n, GLuint* out) { for (GLsizei i = 0; i < n; ++i) out[i] = 1; }
// The in-game menu's overlay GL calls (not drawn by this fake).
void GL_APIENTRY glGenTextures(GLsizei n, GLuint* out) { for (GLsizei i = 0; i < n; ++i) out[i] = 1; }
void GL_APIENTRY glTexParameteri(GLenum, GLenum, GLint) {}
void GL_APIENTRY glTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) {}
void GL_APIENTRY glBindBuffer(GLenum, GLuint) {}
void GL_APIENTRY glBlendEquation(GLenum) {}
void GL_APIENTRY glBlendEquationSeparate(GLenum, GLenum) {}
void GL_APIENTRY glBlendFunc(GLenum, GLenum) {}
void GL_APIENTRY glBlendFuncSeparate(GLenum, GLenum, GLenum, GLenum) {}
void GL_APIENTRY glSamplerParameteri(GLuint, GLenum, GLint) {}
void GL_APIENTRY glPixelStorei(GLenum, GLint) {}
void GL_APIENTRY glReadPixels(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) {}
void GL_APIENTRY glUseProgram(GLuint) {}
// The blit's uniforms (blit.h: size, place, reduce) at locations 1, 2, 3, the rest at 0; each
// glDrawArrays records the values set (fake::blit_draws).
std::mutex g_uniform_mutex;
int g_uniform[4][2];
std::vector<std::vector<int>> g_draws;
void GL_APIENTRY glUniform1i(GLint at, GLint v) {
  std::lock_guard<std::mutex> lock(g_uniform_mutex);
  if (at > 0 && at < 4) g_uniform[at][0] = v;
}
void GL_APIENTRY glUniform2i(GLint at, GLint v0, GLint v1) {
  std::lock_guard<std::mutex> lock(g_uniform_mutex);
  if (at > 0 && at < 4) g_uniform[at][0] = v0, g_uniform[at][1] = v1;
}
GLint GL_APIENTRY glGetUniformLocation(GLuint, const GLchar* name) {
  if (strcmp(name, "size") == 0) return 1;
  if (strcmp(name, "place") == 0) return 2;
  if (strcmp(name, "reduce") == 0) return 3;
  return 0;
}
void GL_APIENTRY glBindVertexArray(GLuint) {}
void GL_APIENTRY glDrawArrays(GLenum, GLint, GLsizei) {
  std::lock_guard<std::mutex> lock(g_uniform_mutex);
  g_draws.push_back({g_uniform[1][0], g_uniform[1][1], g_uniform[2][0], g_uniform[2][1], g_uniform[3][0]});
}
namespace fake {
int blit_draws(int sx, int sy, int pw, int ph, int reduce) {
  std::lock_guard<std::mutex> lock(g_uniform_mutex);
  const int want[5] = {sx, sy, pw, ph, reduce};
  int n = 0;
  for (const std::vector<int>& d : g_draws) {
    bool match = true;
    for (int i = 0; i < 5; ++i) match = match && (want[i] == -1 || want[i] == d[size_t(i)]);
    n += match;
  }
  return n;
}
} // namespace fake
void GL_APIENTRY glFinish(void) {}
GLenum GL_APIENTRY glGetError(void) { return g_error.exchange(GL_NO_ERROR); }
void GL_APIENTRY glGetIntegerv(GLenum, GLint* data) { *data = 0; }
GLuint GL_APIENTRY glCreateProgram(void) { return 2; }
void GL_APIENTRY glAttachShader(GLuint, GLuint) {}
void GL_APIENTRY glLinkProgram(GLuint) {}
void GL_APIENTRY glDeleteProgram(GLuint) {}
void GL_APIENTRY glGenVertexArrays(GLsizei n, GLuint* arrays) {
  for (GLsizei i = 0; i < n; ++i) arrays[i] = 3;
}
void GL_APIENTRY glDeleteVertexArrays(GLsizei, const GLuint*) {}

// --- the replay library (runtime/pica/replay): a session that accepts every frame --------------
Session* session_open() {
  if (g_session_fails.load()) return nullptr;
  ++g_sessions;
  return new Session;
}
// As the replay does after its GL work: an error left in GL's flag fails the frame.
int session_frame(Session* s, const uint8_t*, uint32_t, uint32_t, const Shot*) {
  if (const int ms = g_frame_ms.load(); ms > 0) { // a replay of a given length
    struct timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
    nanosleep(&t, nullptr);
  }
  if (int(s->frames) == g_stop_at.load()) return 3; // a STOP, the frame not replayed
// The draws of frame k that stop (fake::draw_stop_at, then the test hook's): left
// out under session_leave_out_draws, each kind's first line kept; else a STOP with its line.
  const uint32_t k = s->first + s->frames;
  static char stop_line[160];
  auto draw_stops = [s](const char* line) {
    if (!s->leave) {
      snprintf(stop_line, sizeof stop_line, "%s", line);
      g_session_why = stop_line;
      return true;
    }
    ++s->left_out;
    const size_t len = size_t(strstr(line, " frame ") - line);
    for (uint32_t i = 0; i < s->kinds; ++i)
      if (strncmp(s->kind[i], line, len) == 0 && s->kind[i][len] == ' ') return false;
    if (s->kinds < 8) snprintf(s->kind[s->kinds++], sizeof s->kind[0], "%s", line);
    return false;
  };
  char line[160];
  for (auto& d : g_draw_stops) {
    if (d.frame.load() != int(k)) continue;
    snprintf(line, sizeof line, "pica: STOP fake draw kind %d frame %u", d.kind.load(), k);
    if (draw_stops(line)) return 3;
  }
  if (s->force != 0 && !s->forced && k >= s->force) {
    s->forced = true;
    snprintf(line, sizeof line,
             "pica: STOP DRAWELEMENTS (0x22F) forced by the test hook pica_stop_frame frame %u", k);
    if (draw_stops(line)) return 3;
  }
// A measured frame makes one count-path query of 0.1 ms (profile.h), so the app's
// LATE lines have queries to sum.
  if (profile::on) ++profile::query_count, profile::query_ns += 100000;
  ++s->frames;
  ++g_frames;
  return glGetError() == GL_NO_ERROR ? 0 : 2;
}
const char* session_line(const Session*) { return g_session_why; }
void session_leave_out_draws(Session* s) { s->leave = true; }
uint32_t session_left_out_kinds(const Session* s) { return s->kinds; }
const char* session_left_out_line(const Session* s, uint32_t i) {
  return i < s->kinds ? s->kind[i] : nullptr;
}
uint64_t session_left_out_draws(const Session* s) { return s->left_out; }
void session_force_draw_stop(Session* s, uint32_t frame) { s->force = frame, s->forced = false; }
// The renderer's part as one line "fake renderer <frame>", the frame the session takes
// next (as session_save writes it: through <path>.tmp and a rename).
bool session_save(Session* s, const char* path) {
  if (g_save_fails.load()) {
    g_session_why = "renderer state: a buffer was drawn into since the last FLUSH (fake)";
    return false;
  }
  char tmp[4200];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE* f = fopen(tmp, "w");
  if (f == nullptr) {
    g_session_why = "renderer state: cannot create the file (fake)";
    return false;
  }
  fprintf(f, "fake renderer %u\n", s->first + s->frames);
  if (fclose(f) != 0 || rename(tmp, path) != 0) {
    g_session_why = "renderer state: cannot write the file (fake)";
    return false;
  }
  ++g_renderer_saves;
  return true;
}
Session* session_open_state(const char* path, uint32_t* frame) {
  FILE* f = fopen(path, "r");
  unsigned n = 0;
  const bool ok = f != nullptr && fscanf(f, "fake renderer %u", &n) == 1;
  if (f != nullptr) fclose(f);
  if (!ok) {
    g_session_why = "renderer state: not a renderer state of this version (fake)";
    return nullptr;
  }
  ++g_sessions;
  Session* s = new Session;
  s->first = *frame = n;
  return s;
}
uint32_t session_screen_texture(Session*, int screen, uint32_t* rows, uint32_t* gl_w,
                                uint32_t* gl_h) {
  *rows = screen == 0 ? 400 : 320;
  if (screen == 0 && g_first_top_w.load() != 0 && g_top_textures++ == 0) { // fake::first_top_width
    if (gl_w != nullptr) *gl_w = uint32_t(g_first_top_w.load());
    if (gl_h != nullptr) *gl_h = 2 * *rows;
    return 7;
  }
// At the panels' size with targets::native_screens (Targets::screen_texture), else 1x.
// With targets::twice_screens, at twice the screens' sizes (480x800, 480x640).
  const bool native = targets::native_screens, twice = native && targets::twice_screens;
  if (gl_w != nullptr) *gl_w = twice ? 480 : native ? targets::screen_size[screen][0] : 240;
  if (gl_h != nullptr) *gl_h = twice ? 2 * *rows : native ? targets::screen_size[screen][1] : *rows;
  return 7;
}
bool session_screen_loaded(const Session*, int) { return true; }
// Frames 1, 1 + n, 1 + 2n, ... (session_frame calls) change the screens.
uint32_t session_screen_changes(const Session* s) {
  const int n = g_change_every.load();
  int f = s->frames;
  if (const int from = g_pause_from.load(), len = g_pause_len.load(); len > 0 && f >= from)
    f = f < from + len ? from - 1 : f - len; // nothing changes in the pause
  return uint32_t((f + n - 1) / n);
}
// Per screen: the top's are all of them; the bottom's the 1st, (1 + m)th, ... (fake::bottom_change_every).
uint32_t session_screen_changes_of(const Session* s, int screen) {
  const uint32_t all = session_screen_changes(s);
  if (screen != 1) return all;
  const uint32_t m = uint32_t(g_bottom_every.load());
  return (all + m - 1) / m;
}
void session_close(Session* s) {
  if (s == nullptr) return;
  --g_sessions;
  delete s;
}

namespace targets {
Targets::~Targets() {}
bool Targets::flush(const pica::Gpu&, uint32_t*) { return true; }
bool Targets::invalidate(const pica::Gpu&, uint32_t*) { return true; }
bool Targets::depth_check(uint32_t, uint32_t, uint32_t) {
// A start-up of a given length (fake::depth_check_ms, per part).
  const int ms = g_depth_check_ms.load();
  if (ms > 0) {
    struct timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
    nanosleep(&t, nullptr);
  }
  return true;
}
} // namespace targets

// The program-binary cache's switch (fshader.h); the fake replay links no program.
// The log of links in play the app hands fshader (fake::link_log calls it).
namespace fshader {
void set_binary_dir(const char*) {}
std::atomic<void (*)(const char*, uint64_t, uint64_t, double)> g_link_log{nullptr};
void set_link_log(void (*log)(const char*, uint64_t, uint64_t, double)) { g_link_log.store(log); }
// The log of binary loads in play the app hands fshader; the fake replay loads none itself.
std::atomic<LoadLog> g_load_log{nullptr};
void set_load_log(LoadLog log) { g_load_log.store(log); }
// The keys the app preloads are kept (fake::preloaded) and all count as held;
// at the drop, on the render thread before the app writes its list, the draws' loads set with
// fake::preload_draws are told to the app's load log (the fake replay draws no pair itself), and
// the held keys no told "preloaded" load took are the ones dropped.
uint64_t g_preload_keys[16];
uint32_t g_npreload = 0, g_preload_calls = 0, g_nheld = 0, g_room_asks = 0;
const char* const* g_draw_stages = nullptr;
const uint64_t* g_draw_keys = nullptr;
uint32_t g_ndraws = 0;
// As fshader.cpp's: `room` is asked before each key is loaded, and the first false ends it.
uint32_t preload(const uint64_t* keys, uint32_t n, bool (*room)()) {
  ++g_preload_calls;
  g_npreload = 0, g_room_asks = 0;
  for (uint32_t i = 0; i < n && g_npreload < 16; ++i) {
    if (room != nullptr) {
      ++g_room_asks;
      if (!room()) break;
    }
    g_preload_keys[g_npreload++] = keys[i];
  }
  g_nheld = g_npreload;
  return g_npreload;
}
uint32_t preload_drop() {
  uint32_t taken = 0;
  if (const LoadLog log = g_load_log.load())
    for (uint32_t i = 0; i < g_ndraws; ++i) {
      log(g_draw_stages[i], g_draw_keys[i], 1.0, true);
      if (strstr(g_draw_stages[i], "preloaded") != nullptr) ++taken;
    }
  g_ndraws = 0;
  const uint32_t left = g_nheld - (taken < g_nheld ? taken : g_nheld);
  g_nheld = 0;
  return left;
}
// The pair queue the app hands fshader unless lever bit 5 (pairlink.h).
std::atomic<PairQueue> g_pair_queue{nullptr};
void set_pair_queue(PairQueue queue) { g_pair_queue.store(queue); }
} // namespace fshader
// The pair thread (pairlink.h): no thread here, its starts and stops counted (fake.h).
namespace pairlink {
std::atomic<int> g_starts{0}, g_stops{0};
std::atomic<bool> g_running{false};
bool start(void*, uint32_t, char*, size_t) {
  ++g_starts;
  g_running = true;
  return true;
}
void stop() {
  if (g_running.exchange(false)) ++g_stops;
}
void queue(uint64_t, const char*, const char*) {}
void set_log(Log) {}
Counts counts() { return {}; }
} // namespace pairlink
namespace fake {
void pair_thread(int* starts, int* stops, bool* queue_set) {
  *starts = pairlink::g_starts.load(), *stops = pairlink::g_stops.load();
  *queue_set = fshader::g_pair_queue.load() != nullptr;
}
uint32_t preload_room_asks() { return fshader::g_room_asks; }
uint32_t preloaded(uint64_t* keys, uint32_t cap) {
  if (fshader::g_preload_calls == 0) return 0xFFFFFFFFu;
  const uint32_t n = fshader::g_npreload < cap ? fshader::g_npreload : cap;
  memcpy(keys, fshader::g_preload_keys, sizeof(uint64_t) * n);
  return n;
}
void preload_draws(const char* const* stages, const uint64_t* keys, uint32_t n) {
  fshader::g_draw_stages = stages, fshader::g_draw_keys = keys, fshader::g_ndraws = n;
}
bool link_log(const char* stage, uint64_t glsl_hash, uint64_t key, double ms) {
  const auto log = fshader::g_link_log.load();
  if (log == nullptr) return false;
  log(stage, glsl_hash, key, ms);
  return true;
}
} // namespace fake

namespace pipeline {
uint32_t levers = 0; // the renderer's lever (pipeline.h); no pipeline here
} // namespace pipeline

namespace targets {
bool native_screens = false; // targets.h's switch; the app sets it
bool twice_screens = false; // the same
uint32_t screen_size[2][2] = {{384, 640}, {480, 640}}; // the same
} // namespace targets

namespace profile {
bool on = false, finish = false;
uint64_t ns[kStages];
uint64_t count[kStages];
uint64_t query_ns = 0, query_count = 0;
void reset() {
  for (uint64_t& v : ns) v = 0;
  for (uint64_t& v : count) v = 0;
  query_ns = query_count = 0;
}
DrawChanges changes; // no pipeline here: nothing counts draws
void format_changes(char* buf, unsigned long size) {
  if (size > 7) memcpy(buf, "0 draws", 8);
}
// Slow texture misses: no textures here, so none is kept; the memory counters are
// never readable, so a measured run says so (t_app measure-pictures).
uint64_t tex_slow_ns = 0;
bool tex_mem_each = false;
TexMiss tex_slow[kTexSlowMax];
uint32_t tex_slow_n = 0, tex_slow_lost = 0;
void memstat_read(MemStat* m) { memset(m, 0, sizeof *m); }
void tex_mem_mark() {}
const MemStat& tex_mem_marked() {
  static const MemStat none = {};
  return none;
}
void format_tex_miss(char* buf, unsigned long size, const TexMiss& m) {
  snprintf(buf, size, "TEXMISS addr 0x%08x", m.addr);
}
} // namespace profile

#ifndef APP_LINUX_CORE_TEST
// The host platform seam (app_core.h): the fake EGL display and windows, its frame timestamps and
// presentation-time entry points, and the stubs for the menu's platform queries.
namespace {
using NextId = EGLBoolean (*)(EGLDisplay, EGLSurface, uint64_t*);
using FrameTimes = EGLBoolean (*)(EGLDisplay, EGLSurface, uint64_t, EGLint, const EGLint*,
                                  int64_t*);
using Supported = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint);
using Compositor = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, const EGLint*, int64_t*);
using PresentationTime = EGLBoolean (*)(EGLDisplay, EGLSurface, int64_t);
NextId g_p_next_id = nullptr;
FrameTimes g_p_frame_times = nullptr;
Supported g_p_supported = nullptr;
Compositor g_p_compositor = nullptr;
PresentationTime g_p_presentation = nullptr;
constexpr EGLint kTimestamps = 0x3430, kCompositeDeadline = 0x3431, kCompositeInterval = 0x3432,
                 kCompositeToPresent = 0x3433;
constexpr EGLint kStampToken[platform::kStamps] = {0x3435, 0x3436, 0x3437, 0x3439, 0x343A, 0x3438};
} // namespace

namespace platform {
EGLDisplay egl_display() { return eglGetDisplay(EGL_DEFAULT_DISPLAY); }
bool swap(int, EGLDisplay display, EGLSurface s) { return eglSwapBuffers(display, s) == EGL_TRUE; }
bool has_window(int i) { return g_platform_window[i] != nullptr; }
EGLSurface window_surface(int i, EGLDisplay display, EGLConfig config) {
  return eglCreateWindowSurface(display, config, g_platform_window[i], nullptr);
}
void release_window(int i) {
  if (g_platform_window[i] != nullptr) ANativeWindow_release(g_platform_window[i]);
  g_platform_window[i] = nullptr;
}
DisplayTimes display_times(const char* egl_ext) {
  g_p_next_id = nullptr, g_p_frame_times = nullptr, g_p_supported = nullptr;
  g_p_compositor = nullptr, g_p_presentation = nullptr;
  bool usable = egl_ext != nullptr && strstr(egl_ext, "EGL_ANDROID_get_frame_timestamps") != nullptr;
  if (usable) {
    g_p_next_id = reinterpret_cast<NextId>(eglGetProcAddress("eglGetNextFrameIdANDROID"));
    g_p_frame_times =
        reinterpret_cast<FrameTimes>(eglGetProcAddress("eglGetFrameTimestampsANDROID"));
    g_p_supported =
        reinterpret_cast<Supported>(eglGetProcAddress("eglGetFrameTimestampSupportedANDROID"));
    g_p_compositor =
        reinterpret_cast<Compositor>(eglGetProcAddress("eglGetCompositorTimingANDROID"));
    usable = g_p_next_id != nullptr && g_p_frame_times != nullptr && g_p_supported != nullptr;
  }
  LOG("display clock: EGL_ANDROID_get_frame_timestamps %s", usable ? "yes" : "no");
  const bool pt = egl_ext != nullptr && strstr(egl_ext, "EGL_ANDROID_presentation_time") != nullptr;
  if (pt)
    g_p_presentation = reinterpret_cast<PresentationTime>(
        eglGetProcAddress("eglPresentationTimeANDROID"));
  return DisplayTimes{usable, g_p_compositor != nullptr, g_p_presentation != nullptr};
}
bool frame_times_on(EGLDisplay display, EGLSurface s) {
  return eglSurfaceAttrib(display, s, kTimestamps, EGL_TRUE) == EGL_TRUE;
}
bool frame_time_supported(EGLDisplay display, EGLSurface s, Stamp name) {
  return g_p_supported != nullptr && g_p_supported(display, s, kStampToken[name]) == EGL_TRUE;
}
bool next_frame(EGLDisplay display, EGLSurface s, uint64_t* id) {
  return g_p_next_id != nullptr && g_p_next_id(display, s, id) == EGL_TRUE;
}
bool frame_times(EGLDisplay display, EGLSurface s, uint64_t id, int n, const Stamp* names,
                 int64_t* times) {
  if (g_p_frame_times == nullptr) return false;
  EGLint tokens[platform::kStamps];
  for (int k = 0; k < n; ++k) tokens[k] = kStampToken[names[k]];
  return g_p_frame_times(display, s, id, n, tokens, times) == EGL_TRUE;
}
bool compositor_timing(EGLDisplay display, EGLSurface s, int64_t v[3]) {
  if (g_p_compositor == nullptr) return false;
  const EGLint names[3] = {kCompositeDeadline, kCompositeInterval, kCompositeToPresent};
  return g_p_compositor(display, s, 3, names, v) == EGL_TRUE;
}
bool present_at(EGLDisplay display, EGLSurface s, int64_t t) {
  return g_p_presentation != nullptr && g_p_presentation(display, s, t) == EGL_TRUE;
}
int battery() { return -1; }
int brightness() { return -1; }
void set_brightness(int) {}
bool chooses_size() { return false; }
} // namespace platform
#endif  // APP_LINUX_CORE_TEST

// runtime/pica/replay/glcompat.h's context: the stand-in EGL's context, called OpenGL ES 3.2 (the
// fake has every call); the 3.1 path is runtime/pica's own tests'.
namespace glcompat {
EGLContext create_context(EGLDisplay display, EGLConfig config, EGLContext share) {
  const EGLint a32[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  return eglCreateContext(display, config, share, a32);
}
int minor() { return g_gles_lacking.load() ? 1 : 2; }
bool prepare(const char** why) {
  *why = g_gles_lacking.load() ? "an OpenGL ES 3.1 context without an extension the renderer needs"
                               : nullptr;
  return *why == nullptr;
}
} // namespace glcompat
