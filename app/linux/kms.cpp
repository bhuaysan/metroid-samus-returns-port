// msr-linux's panels: the choice of connector, mode and CRTC per screen and the presents by
// mode set and page flip (kms.h).
#include "kms.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <chrono>

#include "app_log.h"
#include "ledger.h"

namespace kms {

int64_t frame_ns(const Mode& m) {
  if (m.clock_khz != 0 && m.htotal != 0 && m.vtotal != 0)
    return int64_t(m.htotal) * int64_t(m.vtotal) * 1000000 / int64_t(m.clock_khz);
  return m.vrefresh != 0 ? 1000000000 / int64_t(m.vrefresh) : 0;
}
int64_t vblank_ns(const Mode& m) {
  if (m.clock_khz == 0 || m.htotal == 0 || m.vtotal <= m.height) return 0;
  return int64_t(m.vtotal - m.height) * int64_t(m.htotal) * 1000000 / int64_t(m.clock_khz);
}

const char* strip_card(const char* name) {
  if (strncmp(name, "card", 4) != 0) return name;
  const char* p = name + 4;
  if (*p < '0' || *p > '9') return name;
  while (*p >= '0' && *p <= '9') ++p;
  return *p == '-' ? p + 1 : name;
}

namespace {
const char* const kScreen[2] = {"top", "bottom"};

// The connectors' names, for an error that names one missing.
void list_names(const Connector* c, int n, char* out, size_t size) {
  size_t used = 0;
  out[0] = '\0';
  for (int k = 0; k < n && used < size; ++k) {
    const int w = snprintf(out + used, size - used, "%s%s", k == 0 ? "" : " ", c[k].name);
    if (w < 0) break;
    used += size_t(w);
  }
  if (n == 0) snprintf(out, size, "none");
}
}  // namespace

bool choose(const Connector* c, int n, const uint32_t* crtc_ids, int ncrtc,
            const char* const names[2], Panel out[2], char* err, size_t err_size) {
  uint32_t taken = 0;  // CRTCs given to a panel already
  for (int s = 0; s < 2; ++s) {
    const char* want = strip_card(names[s]);
    int k = 0;
    while (k < n && strcmp(c[k].name, want) != 0) ++k;
    if (k == n) {
      char all[256];
      list_names(c, n, all, sizeof all);
      snprintf(err, err_size, "kms: no connector %s for the %s screen (the device has: %s)", want,
               kScreen[s], all);
      return false;
    }
    if (s == 1 && k == out[0].connector) {
      snprintf(err, err_size, "kms: connector %s is named for both screens", want);
      return false;
    }
    if (!c[k].connected) {
      snprintf(err, err_size, "kms: connector %s (the %s screen) is not connected", want, kScreen[s]);
      return false;
    }
    if (c[k].modes <= 0) {
      snprintf(err, err_size, "kms: connector %s (the %s screen) lists no mode", want, kScreen[s]);
      return false;
    }
    int m = 0;
    for (int j = 0; j < c[k].modes; ++j)
      if (c[k].mode[j].preferred) {
        m = j;
        break;
      }
    // Its CRTC: the one driving it now if it may use it and it is free, else the first free one
    // its encoders can drive.
    int crtc = -1;
    const int cur = c[k].current_crtc;
    if (cur >= 0 && cur < ncrtc && (c[k].possible_crtcs >> cur & 1) != 0 && (taken >> cur & 1) == 0)
      crtc = cur;
    for (int j = 0; crtc < 0 && j < ncrtc && j < 32; ++j)
      if ((c[k].possible_crtcs >> j & 1) != 0 && (taken >> j & 1) == 0) crtc = j;
    if (crtc < 0) {
      snprintf(err, err_size, "kms: no free CRTC for connector %s (the %s screen; it may use mask 0x%x of %d)",
               want, kScreen[s], c[k].possible_crtcs, ncrtc);
      return false;
    }
    taken |= 1u << crtc;
    Panel& p = out[s];
    p.connector = k, p.connector_id = c[k].id, p.mode = m;
    p.width = c[k].mode[m].width, p.height = c[k].mode[m].height;
    p.vrefresh = c[k].mode[m].vrefresh;
    p.frame_ns = frame_ns(c[k].mode[m]), p.vblank_ns = vblank_ns(c[k].mode[m]);
    p.crtc = crtc, p.crtc_id = crtc_ids[crtc];
    snprintf(p.name, sizeof p.name, "%s", c[k].name);
  }
  return true;
}

Screens::~Screens() { stop_thread(); }

void Screens::stop_thread() {
  if (!flipper_.joinable()) return;
  {
    Lock l(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  flipper_.join();
}

void Screens::open(const Ops& ops, const Panel panels[2], int flip) {
  stop_thread();
  Lock l(mu_);
  ops_ = ops;
  flip_ = flip;
  stop_ = false;
  events_failed_ = false;
  LOG("kms: held flips %s (--flip %d)",
      flip == kFlipThread   ? "submitted by a thread of their own, each at its time"
      : flip == kFlipPaired ? "of both panels submitted in the bottom's present, each at its time"
                            : "each waited for in its own panel's present",
      flip);
  for (int i = 0; i < 2; ++i) {
    panel_[i] = panels[i];
    state_[i] = State();
    state_[i].owner = this;
    state_[i].index = i;
  }
  if (flip == kFlipThread) flipper_ = std::thread(&Screens::flip_loop, this);
}

// kFlipThread: the held flips, each submitted at its time once its panel's flip in flight has
// completed (a CRTC takes one flip at a time), earliest first; and the device's events, read here
// while a flip is in flight. The wait for a time ends early for a new held flip, a release or the
// stop, and the choice is made again. Only the clock, the page flip and the event read are called
// here: a buffer a completed flip took off the panel (flipped) and a refused flip's buffer are
// given back by the panel's next present (GBM stays on the render thread).
void Screens::flip_loop() {
  errno = 0;
  if (setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), kFlipNice) != 0)
    LOG("kms: the flip thread's nice %d was refused: %s (it keeps the one it inherited)",
        kFlipNice, strerror(errno));
  using Clock = std::chrono::steady_clock;
  Lock l(mu_);
  while (!stop_) {
    int i = -1;
    bool flying = false;
    for (int k = 0; k < 2; ++k) {
      const State& st = state_[k];
      flying = flying || st.queued != nullptr;
      if (st.ready != nullptr && st.queued == nullptr &&
          (i < 0 || st.ready_at < state_[i].ready_at))
        i = k;
    }
    // The wait's clock is the real one (CLOCK_MONOTONIC on Linux, as ops_.now): ready_at was
    // taken from it when the flip was handed over, so the host tests' standing clock ends no wait.
    const Clock::time_point now = Clock::now();
    if (i >= 0 && state_[i].ready_at <= now) {
      State& st = state_[i];
      void* bo = st.ready;
      st.ready = nullptr;
      if (const int r = ops_.page_flip(ops_.ctx, panel_[i].crtc_id, st.ready_fb, &st); r != 0) {
        LOG("FAIL kms: the page flip on %s (the %s screen) was refused: %s", panel_[i].name,
            kScreen[i], strerror(-r));
        st.refused = bo;
        record(st, st.ready_id, kNotShown);
      } else {
        st.queued = bo;
        st.queued_id = st.ready_id;
      }
      cv_.notify_all();
      continue;
    }
    if (flying && !events_failed_) {
      // A slice of at most kEventSliceMs, cut at the next held flip's time: a flip handed over
      // while this reads is seen when the slice ends.
      int ms = kEventSliceMs;
      if (i >= 0) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            state_[i].ready_at - now).count();
        ms = left < 1 ? 1 : left < kEventSliceMs ? int(left) : kEventSliceMs;
      }
      l.unlock();
      const int r = ops_.wait_event(ops_.ctx, ms);  // its handler (flipped) takes the lock
      l.lock();
      if (r < 0) {
        LOG("FAIL kms: reading the DRM events failed: %s", strerror(-r));
        events_failed_ = true;
        cv_.notify_all();
      }
      continue;
    }
    if (i < 0) cv_.wait(l);
    else cv_.wait_until(l, state_[i].ready_at);
  }
}

bool Screens::drained(int i) {
  Lock l(mu_);
  return cv_.wait_for(l, std::chrono::seconds(1), [&] { return state_[i].ready == nullptr; });
}

void* Screens::surface(int i, uint32_t format) {
  Lock l(mu_);
  State& st = state_[i];
  if (st.surface != nullptr) return st.surface;
  // A new surface: its frames count from 1, and the grid is the next mode set's.
  st.next_id = 1, st.queued_id = 0, st.grid = 0, st.grid_given = false, st.due = 0;
  for (Frame& f : st.frames) f = Frame();
  st.surface = ops_.surface_create(ops_.ctx, panel_[i].width, panel_[i].height, format);
  if (st.surface == nullptr)
    LOG("FAIL kms: no GBM surface %ux%u in format %c%c%c%c for %s (the %s screen)", panel_[i].width,
        panel_[i].height, char(format), char(format >> 8), char(format >> 16), char(format >> 24),
        panel_[i].name, kScreen[i]);
  return st.surface;
}

void Screens::record(State& st, uint64_t id, int64_t t) { st.frames[id % kHistory] = Frame{id, t}; }

bool Screens::shown_time(int i, uint64_t id, int64_t* t) const {
  Lock l(mu_);
  const Frame& f = state_[i].frames[id % kHistory];
  if (id == 0 || f.id != id || f.t == kUnknown) return false;
  *t = f.t;
  return true;
}

// The device's calls that can wait, each its own part of the render thread's ledger (ledger.h):
// the held flip's sleep, the event wait, the GBM buffer calls and the DRM calls.
void Screens::hold_until(int64_t t) {
  ledger::Scope s(ledger_, ledger::kHold);
  ops_.sleep_until(ops_.ctx, t);
}
int Screens::wait_event(int timeout_ms) {
  ledger::Scope s(ledger_, ledger::kFlip);
  return ops_.wait_event(ops_.ctx, timeout_ms);
}
void* Screens::lock_front(void* surface) {
  ledger::Scope s(ledger_, ledger::kGbm);
  return ops_.lock_front(ops_.ctx, surface);
}
void Screens::release_bo(void* surface, void* bo) {
  ledger::Scope s(ledger_, ledger::kGbm);
  ops_.release(ops_.ctx, surface, bo);
}
int Screens::framebuffer(void* bo, uint32_t* fb) {
  ledger::Scope s(ledger_, ledger::kDrm);
  return ops_.framebuffer(ops_.ctx, bo, fb);
}
int Screens::set_crtc(const Panel& p, uint32_t fb) {
  ledger::Scope s(ledger_, ledger::kDrm);
  return ops_.set_crtc(ops_.ctx, p, fb);
}
int Screens::page_flip(uint32_t crtc_id, uint32_t fb, void* data) {
  ledger::Scope s(ledger_, ledger::kDrm);
  return ops_.page_flip(ops_.ctx, crtc_id, fb, data);
}

void Screens::flipped(void* data, uint32_t tv_sec, uint32_t tv_usec, uint32_t) {
  State* st = static_cast<State*>(data);
  Lock l(st->owner->mu_);
  // ASSUMPTION: at most one event per queued flip, in order; flips if events arrive twice or
  // out of order (the wrong flip would be recorded). An event with no flip queued is ignored.
  if (st->queued == nullptr) return;
  Screens* o = st->owner;
  if (st->shown != nullptr) {
    // kFlipThread: this is the flip thread; the render thread gives the buffer back (give_back).
    // At most two between presents (the flip in flight and the held one behind it).
    if (o->flip_ != kFlipThread)
      o->release_bo(st->surface, st->shown);
    else if (st->gones < int(sizeof st->gone / sizeof st->gone[0]))
      st->gone[st->gones++] = st->shown;
    else
      LOG("FAIL kms: more buffers off a panel than a surface has; one is not given back");
  }
  st->shown = st->queued;
  st->queued = nullptr;
  if (o->flip_ == kFlipThread) o->cv_.notify_all();
  // The vblank's time: tv_sec and tv_usec of struct drm_event_vblank, CLOCK_MONOTONIC (checked
  // once per run: platform_linux.cpp display_times). A time not after the panel's last one is not
  // a later vblank of the same clock: refused, named once, and the frame's time not known.
  const int64_t t = int64_t(tv_sec) * 1000000000 + int64_t(tv_usec) * 1000;
  if (t <= st->grid) {
    if (!st->refused_logged)
      LOG("kms: a flip event on %s (the %s screen) at %lld ns is not after the last at %lld ns: "
          "its present time is refused", o->panel_[st->index].name, kScreen[st->index],
          (long long)t, (long long)st->grid);
    st->refused_logged = true;
    o->record(*st, st->queued_id, kUnknown);
    return;
  }
  o->record(*st, st->queued_id, t);
  st->grid = t;
}

bool Screens::timing(int i, int64_t v[3]) {
  Lock l(mu_);
  State& st = state_[i];
  const Panel& p = panel_[i];
  st.grid_given = false;
  if (p.frame_ns <= 0) return false;
  v[1] = p.frame_ns, v[2] = p.vblank_ns;
  // The start of the vblank after the frame the last event began; the core advances it by whole
  // periods past its margin (picture_refresh). Without a grid 0, never queued on (present_at).
  v[0] = st.grid != 0 ? st.grid + p.frame_ns - p.vblank_ns : 0;
  st.grid_given = st.grid != 0;
  return true;
}

bool Screens::present_at(int i, int64_t t) {
  Lock l(mu_);
  State& st = state_[i];
  if (!st.grid_given) return false;
  st.grid_given = false;
  st.due = t;
  return true;
}

// The lock is let go while the device's events are read: their handler (flipped) takes it.
bool Screens::wait_flip(Lock& l, int i) {
  State& st = state_[i];
  // kFlipThread: the flip thread reads the events; this waits for what it makes of them. `held`
  // too: until the panel's held flip is submitted as well (a release), else only until there is
  // room for one more held flip (a present: one flip may stay in flight).
  if (flip_ == kFlipThread) return wait_thread(l, i, true);
  // Each call waits at most kFlipTimeoutMs; an event of the other panel ends a wait early, so the
  // whole wait is bounded by the count of events, not by time alone.
  for (int events = 0; st.queued != nullptr; ++events) {
    l.unlock();
    const int r = wait_event(kFlipTimeoutMs);
    l.lock();
    if (r < 0) {
      LOG("FAIL kms: reading the DRM events failed (%s, the %s screen): %s", panel_[i].name,
          kScreen[i], strerror(-r));
      return false;
    }
    if (r == 0 || events >= 64) {
      LOG("FAIL kms: the page flip on %s (the %s screen) did not complete within %d ms",
          panel_[i].name, kScreen[i], kFlipTimeoutMs);
      return false;
    }
  }
  return true;
}

// kFlipThread: until panel i's held flip is submitted, and with `flight` until its flip in flight
// has completed too; false, named, when that takes longer than kFlipTimeoutMs or the events
// cannot be read.
bool Screens::wait_thread(Lock& l, int i, bool flight) {
  State& st = state_[i];
  const auto done = [&] {
    return events_failed_ || (st.ready == nullptr && (!flight || st.queued == nullptr));
  };
  bool ok;
  {
    ledger::Scope s(ledger_, ledger::kFlip);
    ok = cv_.wait_for(l, std::chrono::milliseconds(kFlipTimeoutMs), done);
  }
  if (events_failed_) return false;  // named by the flip thread
  if (!ok)
    LOG("FAIL kms: the page flip on %s (the %s screen) did not complete within %d ms",
        panel_[i].name, kScreen[i], kFlipTimeoutMs);
  return ok;
}

// kFlipThread: the buffers the flip thread took off panel i go back to its surface.
void Screens::give_back(State& st) {
  for (int k = 0; k < st.gones; ++k) release_bo(st.surface, st.gone[k]);
  st.gones = 0;
}

bool Screens::present(int i) {
  Lock l(mu_);
  State& st = state_[i];
  const int64_t due = st.due;
  st.due = 0;
  if (flip_ == kFlipThread) {
    bool ok = true;
    if (st.refused != nullptr) {  // named by the flip thread
      release_bo(st.surface, st.refused);
      st.refused = nullptr;
      ok = false;
    }
    return present_one(l, i, due) && ok;
  }
  if (flip_ != kFlipPaired) return present_one(l, i, due);
  bool ok = true;
  // A held flip of this panel still ready: the present it waited for never came. It goes out
  // first, so that the panel's flips stay in their order.
  if (st.ready != nullptr) {
    if (!st.late_logged)
      LOG("kms: a held flip on %s (the %s screen) waited for the next present", panel_[i].name,
          kScreen[i]);
    st.late_logged = true;
    ok = submit_ready();
  }
  ok = present_one(l, i, due) && ok;
  // The top's held flip waits for the bottom's present when the bottom's surface shows by flips;
  // every other present submits what is held.
  const bool pair = i == 0 && state_[1].surface != nullptr && state_[1].mode_set;
  if (!pair) ok = submit_ready() && ok;
  return ok;
}

// The held flips, earliest first, each submitted at its time; the panel's frame then waits for its
// event (kPending), or was never shown (refused).
bool Screens::submit_ready() {
  bool ok = true;
  for (;;) {
    int i = -1;
    for (int k = 0; k < 2; ++k)
      if (state_[k].ready != nullptr && (i < 0 || state_[k].ready_due < state_[i].ready_due)) i = k;
    if (i < 0) return ok;
    State& st = state_[i];
    void* bo = st.ready;
    st.ready = nullptr;
    if (ops_.now(ops_.ctx) < st.ready_due) hold_until(st.ready_due);
    if (const int r = page_flip(panel_[i].crtc_id, st.ready_fb, &st); r != 0) {
      LOG("FAIL kms: the page flip on %s (the %s screen) was refused: %s", panel_[i].name,
          kScreen[i], strerror(-r));
      release_bo(st.surface, bo);
      record(st, st.ready_id, kNotShown);
      ok = false;
      continue;
    }
    st.queued = bo;
    st.queued_id = st.ready_id;
  }
}

bool Screens::present_one(Lock& l, int i, int64_t due) {
  State& st = state_[i];
  if (st.surface == nullptr) return false;
  // This swap's frame: never shown until its buffer is scanned out or queued.
  const uint64_t id = st.next_id++;
  record(st, id, kNotShown);
  if (flip_ == kFlipThread) {
    // One flip may be in flight and one held behind it; this present's goes behind those, so it
    // waits only for the held one to be submitted (the flip before it completed). The buffers
    // the completed flips took off the panel are given back first: the surface needs one free
    // for the next picture.
    if (!wait_thread(l, i, false)) return false;
    give_back(st);
  } else if (!wait_flip(l, i)) {
    return false;
  }
  void* bo = lock_front(st.surface);
  if (bo == nullptr) {
    LOG("FAIL kms: no front buffer on %s's surface after the swap", panel_[i].name);
    return false;
  }
  uint32_t fb = 0;
  if (const int r = framebuffer(bo, &fb); r != 0) {
    LOG("FAIL kms: no framebuffer for %s's buffer: %s", panel_[i].name, strerror(-r));
    release_bo(st.surface, bo);
    return false;
  }
  if (!st.mode_set) {
    const Panel& p = panel_[i];
    if (const int r = set_crtc(p, fb); r != 0) {
      LOG("FAIL kms: setting %s (the %s screen) to %ux%u@%u on CRTC %u failed: %s%s", p.name,
          kScreen[i], p.width, p.height, p.vrefresh, p.crtc_id, strerror(-r),
          r == -13 ? " (another program holds the display: DRM master)" : "");
      release_bo(st.surface, bo);
      return false;
    }
    LOG("kms: %s (the %s screen) %ux%u@%u on CRTC %u", p.name, kScreen[i], p.width, p.height,
        p.vrefresh, p.crtc_id);
    if (st.shown != nullptr) release_bo(st.surface, st.shown);
    st.shown = bo;
    st.mode_set = true;
    ++st.mode_sets;
    record(st, id, kUnknown);  // shown, at a time no event reports
    return true;
  }
  // kFlipThread: every flip is the flip thread's - held until the time the core asked
  // (present_at), or submitted as soon as the flip in flight has completed.
  if (flip_ == kFlipThread) {
    const int64_t now = ops_.now(ops_.ctx);
    int64_t until = due != 0 ? due : now;
    if (until - now > kMaxHoldNs) {
      if (!st.cut_logged)
        LOG("kms: a flip on %s (the %s screen) held %.3f ms for its refresh: cut to %lld ms",
            panel_[i].name, kScreen[i], double(until - now) / 1e6,
            (long long)(kMaxHoldNs / 1000000));
      st.cut_logged = true;
      until = now + kMaxHoldNs;
    }
    st.ready = bo, st.ready_fb = fb, st.ready_id = id, st.ready_due = until;
    st.ready_at = std::chrono::steady_clock::now() +
                  std::chrono::nanoseconds(until > now ? until - now : 0);
    record(st, id, kPending);
    cv_.notify_all();
    return true;
  }
  // Held until the time the core asked (present_at): submitted then, the flip is taken at the
  // next vblank's start, never before it.
  if (due != 0) {
    const int64_t now = ops_.now(ops_.ctx);
    int64_t until = due;
    if (until - now > kMaxHoldNs) {
      if (!st.cut_logged)
        LOG("kms: a flip on %s (the %s screen) held %.3f ms for its refresh: cut to %lld ms",
            panel_[i].name, kScreen[i], double(until - now) / 1e6,
            (long long)(kMaxHoldNs / 1000000));
      st.cut_logged = true;
      until = now + kMaxHoldNs;
    }
    // kFlipPaired: held without blocking this present (submit_ready).
    if (flip_ == kFlipPaired && until > now) {
      st.ready = bo, st.ready_fb = fb, st.ready_id = id, st.ready_due = until;
      record(st, id, kPending);
      return true;
    }
    if (until > now) hold_until(until);
  }
  if (const int r = page_flip(panel_[i].crtc_id, fb, &st); r != 0) {
    LOG("FAIL kms: the page flip on %s (the %s screen) was refused: %s", panel_[i].name,
        kScreen[i], strerror(-r));
    release_bo(st.surface, bo);
    return false;
  }
  st.queued = bo;
  st.queued_id = id;
  record(st, id, kPending);
  return true;
}

void Screens::release(int i) {
  Lock l(mu_);
  State& st = state_[i];
  if (st.surface == nullptr) return;
  if (st.ready != nullptr) {  // a held flip never submitted: never shown
    release_bo(st.surface, st.ready);
    st.ready = nullptr;
    record(st, st.ready_id, kNotShown);
    cv_.notify_all();
  }
  if (st.refused != nullptr) {  // kFlipThread: a refused flip's buffer, its present not come
    release_bo(st.surface, st.refused);
    st.refused = nullptr;
  }
  if (st.queued != nullptr && !wait_flip(l, i)) {
    // The flip never completed: its buffer is given back with the rest (the surface goes).
    release_bo(st.surface, st.queued);
    st.queued = nullptr;
    record(st, st.queued_id, kUnknown);
  }
  give_back(st);
  if (st.shown != nullptr) release_bo(st.surface, st.shown);
  st.shown = nullptr;
  ops_.surface_destroy(ops_.ctx, st.surface);
  st.surface = nullptr;
  st.mode_set = false;
}

int Screens::held(int i) const {
  Lock l(mu_);
  return (state_[i].shown != nullptr ? 1 : 0) + (state_[i].queued != nullptr ? 1 : 0) +
         (state_[i].ready != nullptr ? 1 : 0) + (state_[i].refused != nullptr ? 1 : 0) +
         state_[i].gones;
}

}  // namespace kms
