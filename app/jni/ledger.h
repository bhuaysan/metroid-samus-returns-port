// The render thread's wall second, part by part. One part is current at any time; enter credits
// the wall time and the thread's CPU time since the last boundary to it, so the parts sum to the
// span between two takes exactly - what no part names is kLoop.
// A part's wall minus its CPU is the time the thread was off the CPU in it (asleep, or blocked in
// the driver or the kernel). One clock read pair per boundary. Not locked: the render thread only
// (the present lock, app_core.h, is held across the present's parts). Header-only, so that the
// host tests can run it over a fake clock.
#ifndef APP_JNI_LEDGER_H
#define APP_JNI_LEDGER_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

namespace ledger {

enum Part {
  kLoop, // the loop outside every other part: skips, bookkeeping, the guest's frame check
  kWait, // boundary::next: waiting for the guest's frame
  kReplay, // session_frame: the replay (its profile stages are the WINDOW line's)
  kTexture, // session_screen_texture, per screen
  kPresent, // the present's own work: lock, make-current, clear, blit, clock bookkeeping
  kRelease, // eglMakeCurrent(no surface) after the screens' presents
  kLog, // the WINDOW line's own work (the previous line's LOG lands here)
  kSwap, // platform::swap outside the parts below (on Linux: Screens::present's own work)
  kEgl, // eglSwapBuffers (Linux)
  kHold, // a flip held until its time: ops.sleep_until (Linux)
  kFlip, // waiting for the page-flip event: ops.wait_event (Linux)
  kGbm, // gbm lock_front and release_buffer (Linux)
  kDrm, // drmModeAddFB2, SetCrtc and PageFlip (Linux)
  kParts
};

inline const char* name(int p) {
  static const char* const n[kParts] = {"loop", "wait", "replay", "texture", "present",
                                        "release", "log", "swap", "egl", "hold",
                                        "flip-wait", "gbm", "drm"};
  return n[p];
}

struct Clock {
  uint64_t (*wall)(); // CLOCK_MONOTONIC, ns
  uint64_t (*cpu)(); // the calling thread's CPU time, ns
};

inline uint64_t real_wall() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}
inline uint64_t real_cpu() {
  timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

struct Sheet {
  uint64_t wall[kParts] = {}, cpu[kParts] = {};
  uint64_t wall_total() const {
    uint64_t s = 0;
    for (int p = 0; p < kParts; ++p) s += wall[p];
    return s;
  }
  uint64_t cpu_total() const {
    uint64_t s = 0;
    for (int p = 0; p < kParts; ++p) s += cpu[p];
    return s;
  }
};

class Ledger {
 public:
  Ledger() : clock_{real_wall, real_cpu} {}
  explicit Ledger(Clock c) : clock_(c) {}
// Makes `p` current; the time since the last boundary goes to the part that was. Returns that.
  Part enter(Part p) {
    const uint64_t w = clock_.wall(), c = clock_.cpu();
    if (started_) {
      sheet_.wall[cur_] += w - w0_;
      sheet_.cpu[cur_] += c - c0_;
    }
    started_ = true, w0_ = w, c0_ = c;
    const Part prev = cur_;
    cur_ = p;
    return prev;
  }
// The sheet since the last take, closed at this instant; the next one starts here.
  Sheet take() {
    enter(cur_);
    const Sheet s = sheet_;
    sheet_ = Sheet();
    return s;
  }

 private:
  Clock clock_;
  Sheet sheet_;
  Part cur_ = kLoop;
  bool started_ = false;
  uint64_t w0_ = 0, c0_ = 0;
};

// The render thread's ledger (the one app.cpp and the Linux platform share).
inline Ledger& render() {
  static Ledger l;
  return l;
}

// Makes `p` current for a scope, then the part that was. A null ledger does nothing.
class Scope {
 public:
  Scope(Ledger* l, Part p) : l_(l), prev_(l != nullptr ? l->enter(p) : p) {}
  ~Scope() {
    if (l_ != nullptr) l_->enter(prev_);
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  Ledger* l_;
  Part prev_;
};

// "LEDGER <s> s: wall total W ms, cpu total C ms; wall ms loop .. ; cpu ms loop .. ; replay
// stages S ms" - the second's whole wall time by part (the parts sum to W), then each part's CPU.
// `stages_ms`: the replay's profile stages in the same second (the WINDOW line's), to be read
// against the replay part.
inline int format(char* out, size_t n, double seconds, const Sheet& s, double stages_ms) {
  int k = snprintf(out, n, "LEDGER %.0f s: wall total %.1f ms, cpu total %.1f ms; wall ms", seconds,
                   double(s.wall_total()) / 1e6, double(s.cpu_total()) / 1e6);
  for (int p = 0; p < kParts && k >= 0 && size_t(k) < n; ++p)
    k += snprintf(out + k, n - size_t(k), " %s %.1f", name(p), double(s.wall[p]) / 1e6);
  if (k >= 0 && size_t(k) < n) k += snprintf(out + k, n - size_t(k), "; cpu ms");
  for (int p = 0; p < kParts && k >= 0 && size_t(k) < n; ++p)
    k += snprintf(out + k, n - size_t(k), " %s %.1f", name(p), double(s.cpu[p]) / 1e6);
  if (k >= 0 && size_t(k) < n)
    k += snprintf(out + k, n - size_t(k), "; replay stages %.1f ms", stages_ms);
  return k;
}

} // namespace ledger

#endif // APP_JNI_LEDGER_H
