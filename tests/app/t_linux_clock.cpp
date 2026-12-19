// msr-linux's display clock on the host (app/linux/platform_linux.cpp and kms.cpp over a fake
// DRM device with a fake CLOCK_MONOTONIC): the platform functions the core paces and measures
// with (app_core.h "The display's clock"), called in the core's order (app.cpp DisplayClock):
// a flip's event time is its picture's present time; the mode's frame duration and blanking are
// the timing; a flip is held for the refresh the core chose; a picture whose flip missed its
// vblank is counted late (and 2 or more), one shown a refresh early early, a load pause apart - by
// the core's own rule (ontime.h, as DisplayClock::poll applies it); event times not
// CLOCK_MONOTONIC are refused by name.
// Usage: t_linux_clock; prints "PASS linux_clock" last.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "app_core.h"
#include "kms.h"
#include "ontime.h"
#include "platform_linux.h"

namespace {
std::vector<std::string> g_log;
int g_fail = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++g_fail;
  }
}
bool logged(const char* part) {
  for (const std::string& l : g_log)
    if (l.find(part) != std::string::npos) return true;
  return false;
}
}  // namespace

void app_log(const char* fmt, ...) {
  char line[1024];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  g_log.push_back(line);
}

// --- EGL: what platform_linux.cpp calls; every call succeeds --------------------------------
namespace {
int g_egl_surfaces = 0;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay, EGLConfig, EGLint attribute, EGLint* value) {
  *value = attribute == EGL_NATIVE_VISUAL_ID ? 0x34325258 : 0;  // XR24
  return EGL_TRUE;
}
EGLSurface eglCreatePlatformWindowSurface(EGLDisplay, EGLConfig, void*, const EGLAttrib*) {
  return reinterpret_cast<EGLSurface>(intptr_t(0x1000 + ++g_egl_surfaces));
}
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface) { return EGL_TRUE; }

namespace {

// --- the device: a panel whose vblanks end at base + k * P, its start VB before ------------------
// The mode: 640x480, htotal 800, vtotal 525, pixel clock 25200 kHz: a frame 16666666 ns, its
// 45 blanking lines 1428571 ns.
constexpr int64_t P = 16666666, VB = 1428571;
constexpr int64_t kBase = 10003000000;  // a vblank's end, 10.003 s
struct Flip {
  void* data;
  int64_t at;  // the end of the vblank it is taken at
};
struct Dev {
  int64_t now = 10000000000;  // 10 s
  int monotonic = 1;
  int next_bo = 1;
  int miss = 0;               // the next flip is taken `miss` vblanks late (its rendering late)
  int64_t back = 0;           // the next event's time is reported this much earlier
  int flip_result = 0;
  std::vector<Flip> pending;
  std::vector<int64_t> submits, sleeps;
  uint32_t seq = 0;
  // The flips queued with `phase_data` (one panel's) are taken on a grid `phase` later than the
  // other panel's: two panels on two CRTCs, not in step.
  void* phase_data = nullptr;
  int64_t phase = 0;
};
Dev g;

// The end of the first vblank that starts after `t`.
int64_t vblank_after(int64_t t) {
  int64_t k = (t + VB - kBase) / P + 1;
  if (kBase + (k - 1) * P - VB > t) --k;
  return kBase + k * P;
}

void* f_surface_create(void*, uint32_t, uint32_t, uint32_t) { return &g; }
void f_surface_destroy(void*, void*) {}
void* f_lock_front(void*, void*) { return reinterpret_cast<void*>(intptr_t(g.next_bo++)); }
void f_release(void*, void*, void*) {}
int f_framebuffer(void*, void* bo, uint32_t* fb) {
  *fb = uint32_t(reinterpret_cast<intptr_t>(bo));
  return 0;
}
int f_set_crtc(void*, const kms::Panel&, uint32_t) { return 0; }
int f_page_flip(void*, uint32_t, uint32_t, void* data) {
  if (g.flip_result != 0) return g.flip_result;
  g.submits.push_back(g.now);
  const int64_t ph = data == g.phase_data ? g.phase : 0;
  g.pending.push_back(Flip{data, vblank_after(g.now - ph) + ph + g.miss * P});
  g.miss = 0;
  return 0;
}
// The oldest flip completes: the clock goes to its vblank, its event carries that time.
int f_wait_event(void*, int) {
  if (g.pending.empty()) return 0;
  const Flip f = g.pending.front();
  g.pending.erase(g.pending.begin());
  if (f.at > g.now) g.now = f.at;
  const int64_t t = f.at - g.back;
  g.back = 0;
  kms::Screens::flipped(f.data, uint32_t(t / 1000000000), uint32_t(t % 1000000000 / 1000), ++g.seq);
  return 1;
}
int f_monotonic(void*) { return g.monotonic; }
int64_t f_now(void*) { return g.now; }
void f_sleep_until(void*, int64_t t) {
  g.sleeps.push_back(t);
  if (t > g.now) g.now = t;
}
const kms::Ops kOps = {nullptr,       f_surface_create, f_surface_destroy, f_lock_front, f_release,
                       f_framebuffer, f_set_crtc,       f_page_flip,       f_wait_event, f_monotonic,
                       f_now,         f_sleep_until};

// The panels as kms::choose makes them from the device's list.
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

EGLDisplay const kDpy = reinterpret_cast<EGLDisplay>(intptr_t(1));
EGLConfig const kCfg = reinterpret_cast<EGLConfig>(intptr_t(2));
constexpr platform::Stamp kPresent = platform::kDisplayPresentTime;

// A run's start on the fake device: the clock, the top's surface; held flips as `flip`.
EGLSurface start(int monotonic = 1, int flip = kms::Screens::kFlipPaired) {
  g = Dev();
  g.monotonic = monotonic;
  g_log.clear();
  kms::Panel p[2];
  panels(p);
  linux_platform::open(kOps, p, flip);
  platform::display_times("");
  return platform::window_surface(0, kDpy, kCfg);
}
int64_t shown(EGLSurface s, uint64_t id) {
  int64_t t = -9;
  if (!platform::frame_times(kDpy, s, id, 1, &kPresent, &t)) return -9;
  return t;
}
int64_t usec(int64_t t) { return t / 1000 * 1000; }  // an event's time: whole microseconds

void test_mode() {
  kms::Panel p[2];
  panels(p);
  check(p[0].frame_ns == P && p[0].vblank_ns == VB, "the frame and its blanking from the mode's timing");
  const kms::Mode no_timing = {640, 480, 50, true, 0, 0, 0};
  check(kms::frame_ns(no_timing) == 20000000 && kms::vblank_ns(no_timing) == 0,
        "without a timing: 1 / vrefresh, no blanking");
}

void test_present_times() {
  const EGLSurface s = start();
  check(logged("display clock: Linux KMS page-flip events (DRM_CAP_TIMESTAMP_MONOTONIC 1)"),
        "the run says what the display clock is");
  check(platform::frame_times_on(kDpy, s) && platform::frame_time_supported(kDpy, s, kPresent),
        "present times on the panel's surface");
  check(!platform::frame_time_supported(kDpy, s, platform::kRenderingComplete) &&
            !platform::frame_time_supported(kDpy, s, platform::kLatch) &&
            !platform::frame_time_supported(kDpy, s, platform::kCompositionGpuFinished),
        "GPU completion and compositor times not supported");
  uint64_t id = 0;
  check(platform::next_frame(kDpy, s, &id) && id == 1, "the surface's first frame is 1");
  check(platform::swap(0, kDpy, s), "the first present (the mode set)");
  check(shown(s, 1) == -9, "a mode set's picture: its time not known (no event)");
  check(platform::next_frame(kDpy, s, &id) && id == 2, "the next frame is 2");
  g.now += 5000000;
  const int64_t submit = g.now;
  check(platform::swap(0, kDpy, s), "the second present flips");
  check(shown(s, 2) == platform::kStampPending, "its time pending until the flip's event");
  g.now += 30000000;
  check(platform::swap(0, kDpy, s), "the third present (waits for the second's flip)");
  check(shown(s, 2) == usec(vblank_after(submit)),
        "a flip's event time is its picture's present time (the vblank after its submit)");
  check(shown(s, 3) == platform::kStampPending, "the third's pending");
  // A refused flip: never shown.
  g.flip_result = -EINVAL;
  check(!platform::swap(0, kDpy, s) && shown(s, 4) == platform::kStampInvalid,
        "a refused flip's picture was never shown");
  g.flip_result = 0;
  // Past the history: not known.
  for (int k = 0; k < kms::Screens::kHistory + 2; ++k) platform::swap(0, kDpy, s);
  check(shown(s, 2) == -9, "a frame past the history: not known");
  // The bottom's surface is not made: nothing on it.
  check(!platform::next_frame(kDpy, reinterpret_cast<EGLSurface>(intptr_t(7)), &id),
        "a surface of no panel has no frames");
}

void test_timing_and_hold() {
  const EGLSurface s = start();
  int64_t v[3] = {};
  check(platform::compositor_timing(kDpy, s, v) && v[0] == 0 && v[1] == P && v[2] == VB,
        "before a flip event: the mode's interval and blanking, no deadline");
  check(!platform::present_at(kDpy, s, g.now + P), "no queue without the panel's grid");
  platform::swap(0, kDpy, s);  // mode set
  platform::swap(0, kDpy, s);  // a flip
  g.now += 3000000;
  platform::swap(0, kDpy, s);  // its event: the grid
  const int64_t grid = shown(s, 2);
  check(platform::compositor_timing(kDpy, s, v) && v[0] == grid + P - VB && v[1] == P &&
            v[2] == VB,
        "the deadline: the start of the vblank after the last event's frame");
  // The core's choice: the refresh two after the next one it can reach, asked as "shown no
  // earlier than" half a period before it (app.cpp queue_picture).
  const int64_t T = v[0] + v[2] + 3 * P;
  check(platform::present_at(kDpy, s, T - P / 2), "present_at taken on the grid");
  g.sleeps.clear(), g.submits.clear();
  const uint64_t id = linux_platform::screens().next_frame(0);
  // The panel's flip in flight completes first; then the new one is held.
  platform::swap(0, kDpy, s);
  check(g.sleeps.size() == 1 && g.sleeps[0] == T - P / 2 && g.submits.size() == 1 &&
            g.submits[0] == T - P / 2,
        "the flip is held and submitted half a period before its refresh");
  platform::swap(0, kDpy, s);  // waits for it
  const int64_t off = shown(s, id) - T;
  check(off > -2000 && off < 2000,
        "the held flip is shown at the refresh the core chose");
  // present_at is used once: the next present flips at once.
  g.sleeps.clear();
  platform::swap(0, kDpy, s);
  check(g.sleeps.empty(), "a present without present_at is not held");
  // A refresh too far ahead: held kMaxHoldNs, named once.
  platform::compositor_timing(kDpy, s, v);
  platform::present_at(kDpy, s, g.now + 1000000000);
  g.sleeps.clear();
  const int64_t before = g.now;
  platform::swap(0, kDpy, s);
  check(g.sleeps.size() == 1 && g.sleeps[0] <= before + kms::Screens::kMaxHoldNs + 2 * P &&
            logged("kms: a flip on DSI-2 (the top screen) held ") && logged("cut to 100 ms"),
        "a hold beyond 100 ms cut and named");
}

// The core's count of a screen's new pictures against the guest's VBlanks (app.cpp
// DisplayClock::poll: the interval in refreshes rounded, ontime::Counts).
void test_ontime() {
  const EGLSurface s = start();
  constexpr int64_t kRefresh = 16666667;  // DisplayClock::kRefresh
  platform::swap(0, kDpy, s);  // mode set
  platform::swap(0, kDpy, s);  // a flip
  f_wait_event(nullptr, 0);    // its event: the grid
  g.now += 2000000;
  // Pictures every second guest VBlank (frames 2 apart), each queued two refreshes after the
  // last one shown. Picture 4 misses its vblank by one, picture 7 by two (its rendering late);
  // picture 10 comes without a hold right after the one before (one refresh: early); picture 12
  // comes 6 VBlanks after the game's last new picture (a load pause).
  struct Pic {
    uint64_t id;
    uint32_t frame, gap;
  };
  std::vector<Pic> pics;
  uint32_t frame = 10;
  int64_t last_shown = 0;
  for (int k = 0; k < 16; ++k) {
    const uint32_t gap = k == 12 ? 6 : 2;
    frame += gap;
    int64_t v[3] = {};
    platform::compositor_timing(kDpy, s, v);
    if (k != 10) {
      const int64_t base = last_shown != 0 ? last_shown : v[0] + v[2];
      check(platform::present_at(kDpy, s, base + 2 * P - P / 2), "queued");
    }
    if (k == 4) g.miss = 1;
    if (k == 7) g.miss = 2;
    pics.push_back(Pic{linux_platform::screens().next_frame(0), frame, gap});
    platform::swap(0, kDpy, s);
    f_wait_event(nullptr, 0);  // its flip completes before the next picture
    last_shown = shown(s, pics.back().id);
  }
  platform::swap(0, kDpy, s);
  ontime::Counts counts;
  int64_t last = 0;
  uint32_t last_frame = 0;
  for (const Pic& p : pics) {
    const int64_t t = shown(s, p.id);
    check(t > 0, "every picture's present time known");
    if (last != 0) {
      const int64_t r = (t - last + kRefresh / 2) / kRefresh;
      counts.add(r < 0 ? 0 : r, int64_t(p.frame - last_frame), int64_t(p.gap));
    }
    last = t, last_frame = p.frame;
  }
  printf("ontime: on time %llu, late %llu (2+ %llu), early %llu, pauses %llu\n",
         (unsigned long long)counts.on_time, (unsigned long long)counts.late,
         (unsigned long long)counts.late2, (unsigned long long)counts.early,
         (unsigned long long)counts.pauses);
  check(counts.late == 2 && counts.late2 == 1, "the missed vblanks counted late, one by 2+");
  check(counts.early == 1, "the picture a refresh early counted early");
  check(counts.pauses == 1, "the load pause counted apart");
  check(counts.on_time == 11, "the rest on time");
}

void test_refusals() {
  EGLSurface s = start(0);
  check(logged("display clock: refused: the DRM device's event times are not CLOCK_MONOTONIC "
               "(DRM_CAP_TIMESTAMP_MONOTONIC 0, CLOCK_REALTIME)"),
        "CLOCK_REALTIME event times refused by name");
  int64_t v[3] = {};
  uint64_t id = 0;
  check(!platform::frame_times_on(kDpy, s) && !platform::next_frame(kDpy, s, &id) &&
            !platform::compositor_timing(kDpy, s, v) && !platform::present_at(kDpy, s, 1),
        "nothing measured or queued on a refused clock");
  check(platform::swap(0, kDpy, s) && platform::swap(0, kDpy, s), "the presents still go on");
  s = start(-ENOTTY);
  check(logged("(DRM_CAP_TIMESTAMP_MONOTONIC Inappropriate ioctl for device)"),
        "a capability that cannot be read refused by name");
  // An event whose time is not after the panel's last: refused, named once, not known.
  s = start();
  platform::swap(0, kDpy, s);
  platform::swap(0, kDpy, s);
  g.now += 3000000;
  platform::swap(0, kDpy, s);  // frame 2's event
  g.now += 3000000;
  g.back = 2 * P;              // frame 3's event 2 periods back: before frame 2's
  platform::swap(0, kDpy, s);  // frame 3's event
  check(shown(s, 2) > 0 && shown(s, 3) == -9, "an event time not after the last: not known");
  check(logged("kms: a flip event on DSI-2 (the top screen) at "), "the time that went back named");
}

// The seam's claims at their edges - two panels not in step, an event time
// equal to the last, a new surface after a release, a mode of 59.94 Hz, the times KMS does not
// give.
void test_edges() {
  // Two panels on two CRTCs, the bottom's vblanks 7 ms after the top's: each panel's deadline is
  // on its own events' grid (C1 "per panel", C2), and a held bottom flip is shown at the bottom's
  // refresh (C3).
  {
    const EGLSurface top = start();
    const EGLSurface bottom = platform::window_surface(1, kDpy, kCfg);
    platform::swap(0, kDpy, top);     // the mode sets
    platform::swap(1, kDpy, bottom);
    platform::swap(0, kDpy, top);     // the first flips
    platform::swap(1, kDpy, bottom);
    g.phase_data = g.pending.back().data;  // the bottom's flips
    g.phase = 7000000;
    g.pending.back().at = vblank_after(g.submits.back() - g.phase) + g.phase;
    g.now += 3000000;
    platform::swap(0, kDpy, top);     // the top's first event; its frame 3 flips
    platform::swap(1, kDpy, bottom);  // the bottom's first event; its frame 3 flips
    const int64_t gt = shown(top, 2), gb = shown(bottom, 2);
    const int64_t d = ((gb - gt) % P + P) % P;
    check(gt > 0 && gb > 0 && d > g.phase - 2000 && d < g.phase + 2000,
          "edge: the panels' events 7 ms apart on the fake");
    int64_t vt[3] = {}, vb[3] = {};
    check(platform::compositor_timing(kDpy, top, vt) && vt[0] == gt + P - VB,
          "edge: the top's deadline on the top's last event");
    check(platform::compositor_timing(kDpy, bottom, vb) && vb[0] == gb + P - VB,
          "edge: the bottom's deadline on the bottom's last event, not the top's");
    const int64_t T = vb[0] + vb[2] + 2 * P;
    check(platform::present_at(kDpy, bottom, T - P / 2), "edge: the bottom's flip queued");
    const uint64_t id = linux_platform::screens().next_frame(1);
    platform::swap(1, kDpy, bottom);  // both panels' frame 3 events, then the hold
    platform::swap(1, kDpy, bottom);  // its event
    const int64_t off = shown(bottom, id) - T;
    check(off > -2000 && off < 2000, "edge: the bottom's held flip shown at the bottom's refresh");
    check(platform::compositor_timing(kDpy, top, vt) && vt[0] == shown(top, 3) + P - VB,
          "edge: the bottom's events leave the top's grid alone");
    g.phase_data = nullptr, g.phase = 0;
  }
  // A flip event whose time equals the panel's last one (a duplicated or stale time): refused,
  // its picture's time not known - not a second picture in the same refresh (C5) - and the grid
  // stays the last accepted event's.
  {
    const EGLSurface s = start();
    platform::swap(0, kDpy, s);  // the mode set
    platform::swap(0, kDpy, s);  // frame 2 flips
    g.now += 3000000;
    platform::swap(0, kDpy, s);  // frame 2's event; frame 3 flips
    const int64_t t2 = shown(s, 2);
    g.back = g.pending.back().at - t2;  // frame 3's event carries frame 2's time again
    g.now += 3000000;
    platform::swap(0, kDpy, s);  // frame 3's event
    check(t2 > 0 && shown(s, 3) == -9, "edge: an event time equal to the last: not known");
    check(logged("kms: a flip event on DSI-2 (the top screen) at "),
          "edge: the repeated event time named");
    int64_t v[3] = {};
    check(platform::compositor_timing(kDpy, s, v) && v[0] == t2 + P - VB,
          "edge: the grid stays the last accepted event's");
  }
  // A surface made after a release (a new mode set) has no grid until its own first flip event:
  // the old surface's events do not queue its first pictures (C2 "no grid, no queue").
  {
    const EGLSurface s = start();
    platform::swap(0, kDpy, s);
    platform::swap(0, kDpy, s);
    g.now += 3000000;
    platform::swap(0, kDpy, s);  // an event: the old surface's grid
    platform::release_window(0);
    const EGLSurface s2 = platform::window_surface(0, kDpy, kCfg);
    int64_t v[3] = {};
    check(platform::compositor_timing(kDpy, s2, v) && v[0] == 0 &&
              !platform::present_at(kDpy, s2, g.now + P),
          "edge: a new surface has no grid before its own flip events");
    platform::swap(0, kDpy, s2);  // its mode set
    check(platform::compositor_timing(kDpy, s2, v) && v[0] == 0 &&
              !platform::present_at(kDpy, s2, g.now + P),
          "edge: nor after its mode set");
  }
  // A mode of 59.94 Hz (vrefresh rounded to 60): the frame and its blanking from the timing.
  {
    const kms::Mode m = {640, 480, 60, true, 25175, 800, 525};
    check(kms::frame_ns(m) == 16683217 && kms::vblank_ns(m) == 1429990,
          "edge: a 59.94 Hz mode's frame 16683217 ns and blanking 1429990 ns from its timing");
  }
  // The times KMS does not give are absent, never filled with the present time.
  {
    const EGLSurface s = start();
    platform::swap(0, kDpy, s);
    platform::swap(0, kDpy, s);
    g.now += 3000000;
    platform::swap(0, kDpy, s);  // frame 2's event
    check(shown(s, 2) > 0, "edge: frame 2's present time known");
    const platform::Stamp absent[] = {platform::kRenderingComplete, platform::kLatch,
                                      platform::kFirstCompositionStart,
                                      platform::kCompositionGpuFinished,
                                      platform::kLastCompositionStart};
    bool none = true;
    for (const platform::Stamp name : absent) {
      int64_t t = 0;
      if (platform::frame_times(kDpy, s, 2, 1, &name, &t)) none = false;
    }
    const platform::Stamp both[2] = {kPresent, platform::kRenderingComplete};
    int64_t tt[2] = {};
    check(none && !platform::frame_times(kDpy, s, 2, 2, both, tt),
          "edge: GPU completion and compositor times not answered (no number for them)");
  }
}

// Both panels' held flips in one frame, as when a frame takes longer than two refreshes: the core
// presents the top, then the bottom, each queued on its
// own panel's grid (app.cpp queue_picture: the first refresh whose vblank starts the queue margin
// after now, two refreshes after the last); the bottom's vblanks 3.9 ms after the top's. With each
// flip held in its own present (--flip 0) the bottom's refresh is chosen after the top's hold has
// ended, a refresh later, and the frame waits for both holds in a row; with --flip 1 the top's
// present returns at once, both refreshes are chosen together and both flips are held together:
// a frame of 11 ms of work keeps two refreshes a picture on both panels.
struct Paired {
  int64_t period;       // the frames' mean spacing in steady state
  int64_t apart;        // the largest distance of a frame's bottom picture from its top's
  int64_t top_present;  // the longest top present
  int top_sleeps;       // the top presents that slept (held their flip themselves)
  int off_target;       // the pictures not shown at the refresh the core chose
};
Paired run_pair(int flip) {
  constexpr int64_t kWork = 11000000, kDraw = 1000000, kMargin = 11000000, kPhase = 3900000;
  const EGLSurface top = start(1, flip);
  const EGLSurface bottom = platform::window_surface(1, kDpy, kCfg);
  EGLSurface s[2] = {top, bottom};
  platform::swap(0, kDpy, top);  // the mode sets
  platform::swap(1, kDpy, bottom);
  platform::swap(0, kDpy, top);  // the first flips
  platform::swap(1, kDpy, bottom);
  g.phase_data = g.pending.back().data;  // the bottom's flips
  g.phase = kPhase;
  g.pending.back().at = vblank_after(g.submits.back() - g.phase) + g.phase;
  Paired r = {0, 0, 0, 0, 0};
  std::vector<int64_t> targets[2];
  int64_t last[2] = {0, 0};
  std::vector<int64_t> starts;
  std::vector<uint64_t> ids[2];
  for (int f = 0; f < 40; ++f) {
    starts.push_back(g.now);
    g.now += kWork;
    for (int i = 0; i < 2; ++i) {
      int64_t v[3] = {};
      check(platform::compositor_timing(kDpy, s[i], v), "pair: the panel's timing");
      int64_t T = 0;
      if (v[0] != 0) {
        int64_t d = v[0];
        while (d < g.now + kMargin) d += P;
        T = d + v[2];
        while (last[i] != 0 && T < last[i] + 2 * P - P / 2) T += P;
        check(platform::present_at(kDpy, s[i], T - P / 2), "pair: queued");
        last[i] = T;
      }
      targets[i].push_back(T);
      ids[i].push_back(linux_platform::screens().next_frame(i));
      const size_t slept = g.sleeps.size();
      const int64_t t0 = g.now;
      check(platform::swap(i, kDpy, s[i]), "pair: presented");
      if (i == 0 && f >= 20) {
        if (g.now - t0 > r.top_present) r.top_present = g.now - t0;
        if (g.sleeps.size() != slept) ++r.top_sleeps;
      }
      g.now += kDraw;
    }
  }
  r.period = (starts[39] - starts[20]) / 19;
  for (int f = 20; f < 38; ++f) {  // frames whose events have come
    int64_t a = 0, b = 0;
    check(linux_platform::screens().shown_time(0, ids[0][size_t(f)], &a) &&
              linux_platform::screens().shown_time(1, ids[1][size_t(f)], &b) && a > 0 && b > 0,
          "pair: both pictures' present times known");
    for (int i = 0; i < 2; ++i) {
      const int64_t d = (i == 0 ? a : b) - targets[i][size_t(f)];
      if (d < -2000 || d > 2000) ++r.off_target;
    }
    if (b - a > r.apart) r.apart = b - a;
    if (a - b > r.apart) r.apart = a - b;
  }
  g.phase_data = nullptr, g.phase = 0;
  printf("pair --flip %d: a frame every %.3f ms, a frame's pictures up to %.3f ms apart, the top's "
         "present up to %.3f ms, %d top presents slept, %d pictures off their refresh\n",
         flip, double(r.period) / 1e6, double(r.apart) / 1e6, double(r.top_present) / 1e6,
         r.top_sleeps, r.off_target);
  return r;
}

void test_paired() {
  const Paired each = run_pair(kms::Screens::kFlipEach);
  check(logged("kms: held flips each waited for in its own panel's present (--flip 0)"),
        "pair: --flip 0 named");
  const Paired both = run_pair(kms::Screens::kFlipPaired);
  check(logged("kms: held flips of both panels submitted in the bottom's present, each at its time "
               "(--flip 1)"),
        "pair: --flip 1 named");
  check(each.period > 2 * P + P / 2 && each.apart > P,
        "pair: --flip 0, each present in its own: a frame longer than two refreshes, its bottom picture a "
        "refresh after its top's");
  check(both.period == 2 * P || (both.period > 2 * P - 1000 && both.period < 2 * P + 1000),
        "pair: --flip 1: a frame every two refreshes");
  check(each.off_target == 0 && both.off_target == 0,
        "pair: every held picture shown at the refresh the core chose, either way");
  check(both.apart < P, "pair: --flip 1: a frame's two pictures less than a refresh apart");
  check(both.top_sleeps == 0 && both.top_present < P / 4,
        "pair: --flip 1: the top's present does not hold its flip (no sleep, no flip wait)");
}

}  // namespace

int main() {
  test_mode();
  test_present_times();
  test_timing_and_hold();
  test_ontime();
  test_refusals();
  test_edges();
  test_paired();
  if (g_fail != 0) {
    printf("FAIL linux_clock: %d checks\n", g_fail);
    return 1;
  }
  printf("PASS linux_clock\n");
  return 0;
}
