// msr-linux's panels on the host (app/linux/kms.cpp over a fake device): which connector,
// mode and CRTC each 3DS screen gets, every refusal by name, and the presents - the mode set on a
// panel's first present, page flips after it, a flip waited for before the next, the buffers
// given back, a flip that never completes, a refused mode set (DRM master), the release; and the
// flip thread (--flip 2): a present that returns while a flip is in flight, its flip held behind
// that one, the events read by the thread.
// Usage: t_linux_kms; prints "PASS linux_kms" last.
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <mutex>
#include <string>
#include <vector>

#include "kms.h"
#include "ledger.h"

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

namespace {

// --- the device's list ----------------------------------------------------------------------
kms::Connector connector(uint32_t id, const char* name, bool connected, uint32_t crtcs, int current) {
  kms::Connector c = {};
  c.id = id;
  snprintf(c.name, sizeof c.name, "%s", name);
  c.connected = connected;
  c.modes = 2;
  c.mode[0] = kms::Mode{800, 600, 60, false, 0, 0, 0};
  c.mode[1] = kms::Mode{640, 480, 60, true, 0, 0, 0};
  c.possible_crtcs = crtcs;
  c.current_crtc = current;
  return c;
}
const uint32_t kCrtcIds[3] = {51, 52, 53};

void test_choose() {
  const char* const names[2] = {"DSI-2", "DSI-1"};
  char err[256];
  kms::Panel p[2];
  // The RG DS's shape: two DSI connectors, each its own CRTC now; an HDMI one beside them.
  kms::Connector c[3] = {connector(70, "DSI-1", true, 0x3, 0), connector(71, "DSI-2", true, 0x3, 1),
                         connector(72, "HDMI-A-1", false, 0x4, -1)};
  check(kms::choose(c, 3, kCrtcIds, 3, names, p, err, sizeof err), "the RG DS's panels chosen");
  check(p[0].connector_id == 71 && strcmp(p[0].name, "DSI-2") == 0, "top is DSI-2");
  check(p[1].connector_id == 70 && strcmp(p[1].name, "DSI-1") == 0, "bottom is DSI-1");
  check(p[0].crtc_id == 52 && p[1].crtc_id == 51, "each keeps the CRTC that drives it now");
  check(p[0].mode == 1 && p[0].width == 640 && p[0].height == 480, "the preferred mode, not the first");
  // The sysfs names (card0-DSI-2) are taken too; other names swap the screens.
  const char* const sysfs[2] = {"card0-DSI-1", "card0-DSI-2"};
  check(kms::choose(c, 3, kCrtcIds, 3, sysfs, p, err, sizeof err) && p[0].connector_id == 70 &&
            p[1].connector_id == 71,
        "card0-DSI-1 for the top by the command line");
  check(strcmp(kms::strip_card("card12-DSI-1"), "DSI-1") == 0 &&
            strcmp(kms::strip_card("cardx-DSI-1"), "cardx-DSI-1") == 0 &&
            strcmp(kms::strip_card("DSI-1"), "DSI-1") == 0,
        "strip_card only strips cardN-");
  // No preferred mode: the first.
  kms::Connector np[2] = {connector(70, "DSI-1", true, 0x3, -1), connector(71, "DSI-2", true, 0x3, -1)};
  np[0].mode[1].preferred = np[1].mode[1].preferred = false;
  check(kms::choose(np, 2, kCrtcIds, 3, names, p, err, sizeof err) && p[0].mode == 0 &&
            p[0].width == 800,
        "without a preferred mode the first");
  // Neither driven now: the first free CRTC each may use, never the same one.
  check(p[0].crtc_id == 51 && p[1].crtc_id == 52, "free CRTCs in order, one each");
  // Both driven by the same CRTC now (mirrored): the second takes another.
  kms::Connector mirror[2] = {connector(70, "DSI-1", true, 0x3, 0), connector(71, "DSI-2", true, 0x3, 0)};
  check(kms::choose(mirror, 2, kCrtcIds, 3, names, p, err, sizeof err) && p[0].crtc_id == 51 &&
            p[1].crtc_id == 52,
        "a CRTC driving both is kept by the first, the second gets another");
  // The refusals, each by name.
  const char* const n31[2] = {"DSI-3", "DSI-1"};
  const char* const nhdmi[2] = {"DSI-2", "HDMI-A-1"};
  const char* const ntwice[2] = {"DSI-2", "card0-DSI-2"};
  check(!kms::choose(c, 3, kCrtcIds, 3, n31, p, err, sizeof err) &&
            strstr(err, "kms: no connector DSI-3 for the top screen (the device has: DSI-1 DSI-2 HDMI-A-1)") != nullptr,
        "a missing connector named with the device's list");
  check(!kms::choose(c, 3, kCrtcIds, 3, nhdmi, p, err, sizeof err) &&
            strstr(err, "kms: connector HDMI-A-1 (the bottom screen) is not connected") != nullptr,
        "a connector not connected");
  check(!kms::choose(c, 3, kCrtcIds, 3, ntwice, p, err, sizeof err) &&
            strstr(err, "named for both screens") != nullptr,
        "one connector for both screens");
  kms::Connector nomode[2] = {connector(70, "DSI-1", true, 0x3, -1), connector(71, "DSI-2", true, 0x3, -1)};
  nomode[0].modes = 0;
  check(!kms::choose(nomode, 2, kCrtcIds, 3, names, p, err, sizeof err) &&
            strstr(err, "kms: connector DSI-1 (the bottom screen) lists no mode") != nullptr,
        "a connector without a mode");
  kms::Connector one[2] = {connector(70, "DSI-1", true, 0x1, -1), connector(71, "DSI-2", true, 0x1, -1)};
  check(!kms::choose(one, 2, kCrtcIds, 3, names, p, err, sizeof err) &&
            strstr(err, "kms: no free CRTC for connector DSI-1 (the bottom screen") != nullptr,
        "two panels that can only use one CRTC");
  kms::Connector none[2] = {connector(70, "DSI-1", true, 0x8, -1), connector(71, "DSI-2", true, 0x8, -1)};
  check(!kms::choose(none, 2, kCrtcIds, 3, names, p, err, sizeof err) &&
            strstr(err, "no free CRTC for connector DSI-2 (the top screen") != nullptr,
        "a CRTC outside the device's list is not taken");
  check(!kms::choose(c, 0, kCrtcIds, 3, names, p, err, sizeof err) &&
            strstr(err, "(the device has: none)") != nullptr,
        "no connectors at all");
}

// --- the presents -----------------------------------------------------------------------------
struct Fake {
  int surfaces = 0, live_surfaces = 0;
  int next_bo = 1;
  std::vector<int> locked;  // the buffers handed out and not given back
  int set_crtc_calls = 0, flips = 0;
  int set_crtc_result = 0, flip_result = 0, fb_result = 0;
  bool no_front = false, no_surface = false;
  uint32_t last_format = 0;
  std::vector<void*> pending;  // the flips' data, delivered by wait_event
  bool stall = false;          // wait_event delivers nothing (a flip that never completes)
  int event_error = 0;         // wait_event's result when not 0 (reading the events failed)
  int waits = 0;
  std::string order;
  std::vector<uint32_t> crtcs;  // the CRTC of each flip submitted
  uint32_t fail_crtc = 0;       // flip_result only on this CRTC (0: on every one)
};
Fake g;
// --flip 2: the flip thread calls f_page_flip and f_wait_event while the test's thread makes the
// other calls and reads `g`. Never held across kms::Screens::flipped (it takes the screens' lock,
// which the test's thread holds when it calls in here).
std::mutex g_mu;
using Guard = std::lock_guard<std::mutex>;

void* f_surface_create(void*, uint32_t, uint32_t, uint32_t format) {
  Guard lock(g_mu);
  if (g.no_surface) return nullptr;
  ++g.surfaces, ++g.live_surfaces;
  g.last_format = format;
  return &g;
}
void f_surface_destroy(void*, void*) {
  Guard lock(g_mu);
  --g.live_surfaces;
  g.order += "D";
}
void* f_lock_front(void*, void*) {
  Guard lock(g_mu);
  if (g.no_front) return nullptr;
  const int b = g.next_bo++;
  g.locked.push_back(b);
  g.order += "L";
  return reinterpret_cast<void*>(intptr_t(b));
}
void f_release(void*, void*, void* bo) {
  Guard lock(g_mu);
  const int b = int(reinterpret_cast<intptr_t>(bo));
  for (size_t k = 0; k < g.locked.size(); ++k)
    if (g.locked[k] == b) {
      g.locked.erase(g.locked.begin() + long(k));
      g.order += "R";
      return;
    }
  g.order += "?";  // a buffer given back twice or never handed out
}
int f_framebuffer(void*, void* bo, uint32_t* fb) {
  Guard lock(g_mu);
  *fb = 1000 + uint32_t(reinterpret_cast<intptr_t>(bo));
  return g.fb_result;
}
int f_set_crtc(void*, const kms::Panel&, uint32_t) {
  Guard lock(g_mu);
  ++g.set_crtc_calls;
  g.order += "S";
  return g.set_crtc_result;
}
int f_page_flip(void*, uint32_t crtc, uint32_t, void* data) {
  Guard lock(g_mu);
  if (g.flip_result != 0 && (g.fail_crtc == 0 || g.fail_crtc == crtc)) return g.flip_result;
  g.crtcs.push_back(crtc);
  ++g.flips;
  g.pending.push_back(data);
  g.order += "F";
  return 0;
}
int f_wait_event(void*, int) {
  void* d = nullptr;
  uint32_t at = 0;
  {
    Guard lock(g_mu);
    ++g.waits;
    g.order += "W";
    if (g.event_error != 0) return g.event_error;
    if (!g.stall && !g.pending.empty()) {
      d = g.pending.front();
      g.pending.erase(g.pending.begin());
      static uint32_t tick = 0;  // the events' times: one a second, after each other
      at = ++tick;
    }
  }
  if (d == nullptr) {
    usleep(200);  // the device's wait for an event that does not come (the flip thread asks again)
    return 0;
  }
  kms::Screens::flipped(d, at, 0, at);
  return 1;
}
int f_monotonic(void*) { return 1; }
int64_t f_now(void*) { return 0; }
void f_sleep_until(void*, int64_t) {}
const kms::Ops kOps = {nullptr,       f_surface_create, f_surface_destroy, f_lock_front, f_release,
                       f_framebuffer, f_set_crtc,       f_page_flip,       f_wait_event, f_monotonic,
                       f_now,         f_sleep_until};

void panels(kms::Panel p[2]) {
  for (int i = 0; i < 2; ++i) {
    p[i] = kms::Panel();
    p[i].width = 640, p[i].height = 480, p[i].vrefresh = 60, p[i].crtc_id = 51u + uint32_t(i);
    snprintf(p[i].name, sizeof p[i].name, "DSI-%d", 2 - i);
  }
}

void test_present() {
  kms::Panel p[2];
  panels(p);
  {
    g = Fake();
    g_log.clear();
    kms::Screens s;
    s.open(kOps, p);
    check(s.surface(0, 0x34325258) != nullptr && g.last_format == 0x34325258,
          "the surface in the config's format (XR24)");
    check(s.surface(0, 0x34325258) != nullptr && g.surfaces == 1, "one surface per panel until released");
    check(s.present(0) && g.order == "LS" && s.mode_sets(0) == 1 && s.held(0) == 1,
          "the first present sets the mode with the swapped buffer");
    check(logged("kms: DSI-2 (the top screen) 640x480@60 on CRTC 51"), "the mode set's line");
    check(s.present(0) && g.order == "LSLF" && s.held(0) == 2, "the second present flips");
    check(s.present(0) && g.order == "LSLFWRLF" && s.held(0) == 2,
          "the third waits for the second's flip, gives the first buffer back, flips");
    check(g.locked.size() == 2, "two buffers held: the one shown, the one queued");
    for (int k = 0; k < 20; ++k) s.present(0);
    check(g.locked.size() == 2 && s.mode_sets(0) == 1 && g.flips == 22,
          "after 23 presents still two held, one mode set, a flip each");
    s.release(0);
    check(g.locked.empty() && g.live_surfaces == 0 && s.held(0) == 0,
          "the release waits for the flip and gives every buffer back before the surface goes");
    check(g.order.size() >= 4 && g.order.compare(g.order.size() - 4, 4, "WRRD") == 0,
          "release order: wait, both buffers back, surface destroyed");
    check(s.surface(0, 0x34325258) != nullptr && s.present(0) && s.mode_sets(0) == 2,
          "a new surface after the release sets the mode again");
    s.release(0);
  }
  {
    // The two panels' flips interleaved: a wait for one panel handles the other's event too.
    g = Fake();
    kms::Screens s;
    s.open(kOps, p);
    s.surface(0, 1), s.surface(1, 1);
    s.present(0), s.present(1), s.present(0), s.present(1);  // both flipping now
    check(s.present(0) && s.held(0) == 2, "top presents while the bottom's flip is pending");
    check(s.present(1) && s.held(1) == 2, "the bottom's flip was handled by the top's wait");
    check(g.locked.size() == 4, "four buffers held over both panels");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.live_surfaces == 0, "both released clean");
  }
  {
    // A flip that never completes: the present fails by name, and the release still gives the
    // buffers back and destroys the surface.
    g = Fake();
    g_log.clear();
    kms::Screens s;
    s.open(kOps, p);
    s.surface(1, 1);
    s.present(1), s.present(1);
    g.stall = true;
    check(!s.present(1), "a present behind a flip that never completes fails");
    check(logged("FAIL kms: the page flip on DSI-1 (the bottom screen) did not complete within 1000 ms"),
          "the stalled flip named");
    s.release(1);
    check(g.locked.empty() && g.live_surfaces == 0, "a stalled panel released clean");
  }
  {
    // The mode set refused - another program holds the display (EACCES): named; the buffer back.
    g = Fake();
    g_log.clear();
    kms::Screens s;
    s.open(kOps, p);
    s.surface(0, 1);
    g.set_crtc_result = -EACCES;
    check(!s.present(0) && g.locked.empty(), "a refused mode set fails, its buffer back");
    check(logged("FAIL kms: setting DSI-2 (the top screen) to 640x480@60 on CRTC 51 failed: "
                 "Permission denied (another program holds the display: DRM master)"),
          "the refused mode set named, with DRM master");
    g.set_crtc_result = 0;
    check(s.present(0) && s.mode_sets(0) == 1, "the next present sets the mode");
    g.flip_result = -EINVAL;
    g_log.clear();
    check(!s.present(0) && s.held(0) == 1 && logged("FAIL kms: the page flip on DSI-2 (the top screen) was refused: Invalid argument"),
          "a refused flip named, its buffer back, the shown one kept");
    g.flip_result = 0;
    g.fb_result = -ENOMEM;
    g_log.clear();
    check(!s.present(0) && s.held(0) == 1 && logged("FAIL kms: no framebuffer for DSI-2's buffer"),
          "no framebuffer named, its buffer back");
    g.fb_result = 0;
    g.no_front = true;
    check(!s.present(0) && logged("FAIL kms: no front buffer on DSI-2's surface after the swap"),
          "no front buffer named");
    g.no_front = false;
    s.release(0);
    check(g.locked.empty() && g.live_surfaces == 0, "released clean after the refusals");
    check(g.order.find('?') == std::string::npos, "no buffer given back twice");
  }
  {
    g = Fake();
    g_log.clear();
    g.no_surface = true;
    kms::Screens s;
    s.open(kOps, p);
    check(s.surface(1, 0x34325258) == nullptr &&
              logged("FAIL kms: no GBM surface 640x480 in format XR24 for DSI-1 (the bottom screen)"),
          "no GBM surface named with its format");
    check(!s.present(1), "no present without a surface");
    s.release(1);  // nothing to release
    check(g.live_surfaces == 0, "nothing left");
  }
}

// The bounds and stops kms.cpp's own cases leave open.
void test_edges() {
  const char* const names[2] = {"DSI-2", "DSI-1"};
  char err[256];
  kms::Panel p[2];
  // A connector reported as driven by a CRTC its encoders cannot reach: that CRTC is not taken,
  // the panel gets one from its own mask.
  kms::Connector odd[2] = {connector(70, "DSI-1", true, 0x1, -1), connector(71, "DSI-2", true, 0x1, 1)};
  odd[0].possible_crtcs = 0x2;
  check(kms::choose(odd, 2, kCrtcIds, 3, names, p, err, sizeof err) && p[0].crtc_id == 51 &&
            p[1].crtc_id == 52,
        "edge: a current CRTC outside the connector's mask is not used");
  panels(p);
  {
    // A flip that never completes ends the present after one timeout, not after 64 of them.
    g = Fake();
    g_log.clear();
    kms::Screens s;
    s.open(kOps, p);
    s.surface(0, 1);
    s.present(0), s.present(0);
    g.stall = true;
    const int before = g.waits;
    check(!s.present(0) && g.waits - before == 1,
          "edge: a stalled flip fails the present after one wait of kFlipTimeoutMs");
    g.stall = false;
    s.release(0);
  }
  {
    // Reading the DRM events fails: the present fails at once, by name, with the errno.
    g = Fake();
    g_log.clear();
    kms::Screens s;
    s.open(kOps, p);
    s.surface(0, 1);
    s.present(0), s.present(0);
    g.event_error = -EIO;
    const int before = g.waits;
    check(!s.present(0) && g.waits - before == 1 &&
              logged("FAIL kms: reading the DRM events failed (DSI-2, the top screen): Input/output error"),
          "edge: a failed event read fails the present by name after one wait");
    g.event_error = 0;
    s.release(0);
    check(g.locked.empty() && g.live_surfaces == 0, "edge: released clean after a failed read");
  }
  {
    // A flip event for a panel with no flip queued (a stale one) gives nothing back: the buffer
    // scanned out stays held.
    g = Fake();
    kms::Screens s;
    s.open(kOps, p);
    s.surface(0, 1);
    s.present(0), s.present(0);  // the mode set, then a flip
    void* data = g.pending.back();
    s.present(0);  // waits for that flip, flips again
    s.present(0);  // and again: nothing queued between the wait and the next flip
    const size_t held = g.locked.size();
    f_wait_event(nullptr, 0);  // the last flip completes: one shown, nothing queued
    kms::Screens::flipped(data, 0, 0, 0);  // a stale event
    check(g.locked.size() == held - 1 && s.held(0) == 1,
          "edge: a stale flip event releases nothing (the shown buffer kept)");
    s.release(0);
    check(g.locked.empty() && g.order.find('?') == std::string::npos,
          "edge: released clean, nothing given back twice");
  }
}

// --flip 1 (Screens::kFlipPaired, the default): a held top flip is kept ready until the bottom's
// present, which submits both in the order of their times; a ready buffer is counted, given back on
// a release and on a refused flip (named, never shown), and goes out first when the bottom's
// present never came (named once). f_now is 0: every time asked is ahead, so every queued flip is
// held.
void test_paired() {
  kms::Panel p[2];
  panels(p);
  for (kms::Panel& x : p) x.frame_ns = 16666666, x.vblank_ns = 1000000;
  // Both panels flipping, each with a flip event: a grid to queue on.
  const auto begin = [&](kms::Screens& s) {
    g = Fake();
    g_log.clear();
    s.open(kOps, p);
    s.surface(0, 1), s.surface(1, 1);
    s.present(0), s.present(1), s.present(0), s.present(1);
    f_wait_event(nullptr, 0), f_wait_event(nullptr, 0);
    g.order.clear(), g.crtcs.clear();
  };
  const auto queue = [](kms::Screens& s, int i, int64_t t) {
    int64_t v[3] = {};
    return s.timing(i, v) && s.present_at(i, t);
  };
  {
    kms::Screens s;
    begin(s);
    check(logged("kms: held flips of both panels submitted in the bottom's present, each at its "
                 "time (--flip 1)"),
          "paired: the default named");
    const uint64_t top = s.next_frame(0);
    int64_t t = 0;
    check(queue(s, 0, 300) && s.present(0) && g.order == "L" && g.crtcs.empty() && s.held(0) == 2,
          "paired: the top's held flip kept ready, not submitted, its buffer counted");
    check(s.shown_time(0, top, &t) && t == kms::Screens::kPending, "paired: the ready frame pending");
    check(queue(s, 1, 200) && s.present(1) && g.order == "LLFF" && g.crtcs.size() == 2 &&
              g.crtcs[0] == 52 && g.crtcs[1] == 51,
          "paired: the bottom's present submits both, the earlier time first");
    check(s.held(0) == 2 && s.held(1) == 2, "paired: each panel one shown, one queued");
    f_wait_event(nullptr, 0), f_wait_event(nullptr, 0);
    check(s.shown_time(0, top, &t) && t > 0, "paired: the top's frame time from its event");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "paired: released clean");
  }
  {
    // A present without a time (no hold) flips at once, also on the top.
    kms::Screens s;
    begin(s);
    check(s.present(0) && g.order == "LF", "paired: a top present not held flips at once");
    s.release(0), s.release(1);
  }
  {
    // The bottom's present never comes: the top's next present sends the ready flip first.
    kms::Screens s;
    begin(s);
    queue(s, 0, 300), s.present(0);
    check(s.present(0) && g.order == "LFWRLF" && g.crtcs.size() == 2 &&
              logged("kms: a held flip on DSI-2 (the top screen) waited for the next present"),
          "paired: a ready flip without its pair goes out first, named");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "paired: clean after");
  }
  {
    // A release with a ready buffer: given back, its frame never shown.
    kms::Screens s;
    begin(s);
    const uint64_t top = s.next_frame(0);
    queue(s, 0, 300), s.present(0);
    s.release(0);
    int64_t t = 0;
    check(g.crtcs.empty() && s.held(0) == 0 && s.shown_time(0, top, &t) &&
              t == kms::Screens::kNotShown,
          "paired: a released ready buffer given back, its frame never shown");
    check(s.present(1) && g.crtcs.size() == 1, "paired: the bottom alone flips");
    s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "paired: clean after a release");
  }
  {
    // The top's ready flip refused in the bottom's present: named by the top's panel, its buffer
    // back, its frame never shown, the bottom's present false; the bottom's own flip still goes.
    kms::Screens s;
    begin(s);
    const uint64_t top = s.next_frame(0);
    queue(s, 0, 100), s.present(0);
    g.flip_result = -EINVAL;
    g.fail_crtc = 51;
    int64_t t = 0;
    check(!s.present(1) && logged("FAIL kms: the page flip on DSI-2 (the top screen) was refused: "
                                  "Invalid argument"),
          "paired: the top's refused flip fails the bottom's present, named by the top");
    check(s.shown_time(0, top, &t) && t == kms::Screens::kNotShown && s.held(0) == 1 &&
              s.held(1) == 2,
          "paired: the refused top frame never shown, its buffer back; the bottom's flip queued");
    g.flip_result = 0, g.fail_crtc = 0;
    f_wait_event(nullptr, 0);
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "paired: clean after a refusal");
  }
  {
    // --flip 0: each held flip in its own present.
    kms::Screens s;
    g = Fake();
    g_log.clear();
    s.open(kOps, p, kms::Screens::kFlipEach);
    s.surface(0, 1), s.surface(1, 1);
    s.present(0), s.present(1), s.present(0), s.present(1);
    f_wait_event(nullptr, 0), f_wait_event(nullptr, 0);
    g.crtcs.clear();
    check(queue(s, 0, 300) && s.present(0) && g.crtcs.size() == 1 && g.crtcs[0] == 51 &&
              logged("kms: held flips each waited for in its own panel's present (--flip 0)"),
          "paired: --flip 0 submits the top's held flip in its own present");
    s.release(0), s.release(1);
  }
}

// --flip 1's edges the paired cases above leave open: a ready flip refused when the top's next
// present sends it (that present fails, though its own flip is held fine), and a bottom surface
// made again but not shown yet (no mode set: the top's held flip goes out in its own present).
void test_paired_edges() {
  kms::Panel p[2];
  panels(p);
  for (kms::Panel& x : p) x.frame_ns = 16666666, x.vblank_ns = 1000000;
  const auto begin = [&](kms::Screens& s) {
    g = Fake();
    g_log.clear();
    s.open(kOps, p);
    s.surface(0, 1), s.surface(1, 1);
    s.present(0), s.present(1), s.present(0), s.present(1);
    f_wait_event(nullptr, 0), f_wait_event(nullptr, 0);
    g.order.clear(), g.crtcs.clear();
  };
  const auto queue = [](kms::Screens& s, int i, int64_t t) {
    int64_t v[3] = {};
    return s.timing(i, v) && s.present_at(i, t);
  };
  {
    kms::Screens s;
    begin(s);
    const uint64_t first = s.next_frame(0);
    queue(s, 0, 300), s.present(0);
    g.flip_result = -EINVAL, g.fail_crtc = 51;  // the top's CRTC refuses
    const uint64_t second = s.next_frame(0);
    int64_t t = 0, t2 = 0;
    check(queue(s, 0, 400) && !s.present(0) &&
              logged("FAIL kms: the page flip on DSI-2 (the top screen) was refused: Invalid "
                     "argument"),
          "paired edges: a ready flip refused in the top's next present fails that present");
    check(s.shown_time(0, first, &t) && t == kms::Screens::kNotShown && s.shown_time(0, second, &t2) &&
              t2 == kms::Screens::kPending && s.held(0) == 2,
          "paired edges: the refused frame never shown, the next one held ready");
    g.flip_result = 0, g.fail_crtc = 0;
    check(s.present(1) && g.crtcs.size() == 2, "paired edges: the bottom's present sends both");
    f_wait_event(nullptr, 0), f_wait_event(nullptr, 0);
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "paired edges: clean after");
  }
  {
    kms::Screens s;
    begin(s);
    s.release(1);
    s.surface(1, 1);  // made again, its mode not set until its first present
    check(queue(s, 0, 300) && s.present(0) && g.crtcs.size() == 1 && g.crtcs[0] == 51 &&
              s.held(0) == 2,
          "paired edges: the bottom not shown yet, the top's held flip goes out in its own present");
    f_wait_event(nullptr, 0);
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "paired edges: clean after a new bottom");
  }
}

}  // namespace


// --- the render thread's ledger (ledger.h) over a fake clock --------------------------------------
// Every fake device call advances the wall clock by an amount of its own (and the thread's CPU
// clock by less, or not at all for a sleep or a wait) and tallies it under the ledger part it
// belongs to; the ledger's sheet must equal the tally part by part, and sum to the clock's span.
namespace lt {
uint64_t wall = 1000, cpu = 500;
uint64_t want_wall[ledger::kParts], want_cpu[ledger::kParts];
int tick = 0;
uint64_t f_wall() { return wall; }
uint64_t f_cpu() { return cpu; }
void spend(ledger::Part part, uint64_t w, uint64_t c) {
  wall += w, cpu += c;
  want_wall[part] += w, want_cpu[part] += c;
}
void* surface_create(void*, uint32_t, uint32_t, uint32_t) { return &wall; }
void surface_destroy(void*, void*) {}
void* lock_front(void*, void*) {
  spend(ledger::kGbm, 3000, 1000);
  return reinterpret_cast<void*>(intptr_t(++tick));
}
void release(void*, void*, void*) { spend(ledger::kGbm, 5000, 500); }
int framebuffer(void*, void*, uint32_t* fb) {
  spend(ledger::kDrm, 7000, 2000);
  *fb = 9;
  return 0;
}
int set_crtc(void*, const kms::Panel&, uint32_t) {
  spend(ledger::kDrm, 11000, 3000);
  return 0;
}
std::vector<void*> flips;
int page_flip(void*, uint32_t, uint32_t, void* data) {
  spend(ledger::kDrm, 13000, 4000);
  flips.push_back(data);
  return 0;
}
int wait_event(void*, int) {
  if (flips.empty()) return 0;
  spend(ledger::kFlip, 17000, 100);
  void* d = flips.front();
  flips.erase(flips.begin());
  kms::Screens::flipped(d, uint32_t(tick), 0, uint32_t(tick));  // its release is the gbm's own
  return 1;
}
int monotonic(void*) { return 1; }
int64_t now(void*) { return int64_t(wall); }
void sleep_until(void*, int64_t t) {
  if (uint64_t(t) > wall) spend(ledger::kHold, uint64_t(t) - wall, 0);
}
const kms::Ops kLedgerOps = {nullptr,     surface_create, surface_destroy, lock_front, release,
                             framebuffer, set_crtc,       page_flip,       wait_event, monotonic,
                             now,         sleep_until};
}  // namespace lt

void test_ledger() {
  kms::Panel p[2];
  panels(p);
  for (kms::Panel& x : p) x.frame_ns = 16666666, x.vblank_ns = 1000000;
  ledger::Ledger led(ledger::Clock{lt::f_wall, lt::f_cpu});
  kms::Screens s;
  s.open(lt::kLedgerOps, p, kms::Screens::kFlipEach);
  s.set_ledger(&led);
  s.surface(0, 1);
  led.take();
  const uint64_t span0 = lt::wall;
  // The mode set, the first flip, then a flip held 50 ms, then one that waits for its event.
  lt::wall += 2000, lt::cpu += 2000, lt::want_wall[ledger::kLoop] += 2000,
      lt::want_cpu[ledger::kLoop] += 2000;  // the loop's own time between presents
  check(s.present(0) && s.present(0), "ledger: two presents");
  {
    ledger::Scope in_wait(&led, ledger::kFlip);  // the event the next present's timing stands on
    lt::wait_event(nullptr, 0);
  }
  int64_t v[3] = {};
  check(s.timing(0, v) && s.present_at(0, int64_t(lt::wall) + 50000000), "ledger: a flip held");
  check(s.present(0) && s.present(0), "ledger: a held flip, and one that waits for its event");
  const ledger::Sheet sh = led.take();
  bool same = true;
  for (int k = 0; k < ledger::kParts; ++k)
    same = same && sh.wall[k] == lt::want_wall[k] && sh.cpu[k] == lt::want_cpu[k];
  check(same, "ledger: every part is the time its calls took, wall and CPU");
  check(sh.wall[ledger::kHold] >= 49000000 && sh.wall[ledger::kHold] <= 50000000 &&
            sh.wall[ledger::kFlip] > 0 && sh.wall[ledger::kGbm] > 0 && sh.wall[ledger::kDrm] > 0,
        "ledger: the hold, the event wait, gbm and drm are each their own part");
  check(sh.wall_total() == lt::wall - span0, "ledger: the parts sum to the clock's span");
  char line[900];
  ledger::format(line, sizeof line, 1.0, sh, 0.0);
  check(strstr(line, "LEDGER 1 s: wall total") != nullptr && strstr(line, "hold ") != nullptr &&
            strstr(line, "; cpu ms loop") != nullptr,
        "ledger: the line names every part");
  s.release(0);
}

// --flip 2 (Screens::kFlipThread): every flip of a surface after its mode set is handed to the
// flip thread, which submits it at its time once the panel's flip in flight has completed, and
// reads the device's events; a present returns at once while one flip is in flight, and waits
// only while a second one is held behind it; the buffers the completed flips took off the panel
// go back at the panel's next present; a refused flip is named by the thread and fails the
// panel's next present, its buffer given back there; a release takes a held flip back before its
// time. f_now is 0: the thread's wait for a time is the real clock's (a time of 300 ns has passed
// by the next check, one of 10 s has not).
void test_thread() {
  kms::Panel p[2];
  panels(p);
  for (kms::Panel& x : p) x.frame_ns = 16666666, x.vblank_ns = 1000000;
  // Until the thread has submitted every held flip and delivered every event (at most 2 s).
  const auto settle = [](kms::Screens& s) {
    for (int n = 0; n < 2000; ++n) {
      const bool sent = s.drained(0) && s.drained(1);
      {
        Guard lock(g_mu);
        if (sent && (g.pending.empty() || g.stall)) return true;
      }
      usleep(1000);
    }
    return false;
  };
  const auto flips = [] {
    Guard lock(g_mu);
    return g.crtcs;
  };
  const auto held_buffers = [] {
    Guard lock(g_mu);
    return g.locked.size();
  };
  const auto stall = [](bool on) {
    Guard lock(g_mu);
    g.stall = on;
  };
  const auto begin = [&](kms::Screens& s) {
    {
      Guard lock(g_mu);
      g = Fake();
    }
    g_log.clear();
    s.open(kOps, p, kms::Screens::kFlipThread);
    s.surface(0, 1), s.surface(1, 1);
    s.present(0), s.present(1), s.present(0), s.present(1);
    settle(s);
    Guard lock(g_mu);
    g.order.clear(), g.crtcs.clear();
  };
  const auto queue = [](kms::Screens& s, int i, int64_t t) {
    int64_t v[3] = {};
    return s.timing(i, v) && s.present_at(i, t);
  };
  {
    kms::Screens s;
    begin(s);
    check(logged("kms: held flips submitted by a thread of their own, each at its time (--flip 2)"),
          "thread: named");
    const uint64_t top = s.next_frame(0);
    check(queue(s, 0, 300) && s.present(0) && settle(s) && flips().size() == 1 &&
              flips()[0] == 51 && s.held(0) == 2,
          "thread: the top's held flip submitted by the thread; its old buffer waits to go back");
    check(queue(s, 1, 200) && s.present(1) && settle(s) && flips().size() == 2 &&
              flips()[1] == 52,
          "thread: the bottom's held flip submitted by the thread");
    int64_t t = 0;
    check(s.shown_time(0, top, &t) && t > 0, "thread: the flip's time from the event the thread read");
    check(queue(s, 0, 300) && s.present(0) && settle(s) && s.held(0) == 2 && held_buffers() == 4,
          "thread: the next present gives the old buffer back");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "thread: released clean");
  }
  {
    // A flip in flight (its event not come): the next present does not wait for it, its flip is
    // held behind it; the one after that waits. The events then come: both flips complete, in
    // their order, and the buffers go back at the next present.
    kms::Screens s;
    begin(s);
    stall(true);
    const uint64_t first = s.next_frame(0);
    check(s.present(0) && settle(s) && flips().size() == 1 && s.held(0) == 2,
          "thread: a flip in flight");
    check(s.present(0) && flips().size() == 1 && s.held(0) == 3,
          "thread: a present behind a flip in flight returns, its flip held, not submitted");
    int64_t t = 0, t2 = 0;
    check(s.shown_time(0, first, &t) && t == kms::Screens::kPending &&
              s.shown_time(0, first + 1, &t2) && t2 == kms::Screens::kPending,
          "thread: both frames pending");
    check(!s.present(0) &&
              logged("FAIL kms: the page flip on DSI-2 (the top screen) did not complete within 1000 ms"),
          "thread: a third present behind a flip that never completes fails by name");
    stall(false);
    check(settle(s) && flips().size() == 2 && flips()[1] == 51,
          "thread: the held flip submitted once the one in flight completed");
    check(s.shown_time(0, first, &t) && s.shown_time(0, first + 1, &t2) && t > 0 && t2 > t,
          "thread: both frames' times, in their order");
    check(s.held(0) == 3 && s.present(0) && settle(s) && s.held(0) == 2,
          "thread: the two old buffers given back by the next present");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos,
          "thread: clean after flips in flight");
  }
  {
    // A held flip refused: named by the thread, the panel's next present false and the buffer
    // back; the one after that flips again.
    kms::Screens s;
    begin(s);
    const uint64_t top = s.next_frame(0);
    {
      Guard lock(g_mu);
      g.flip_result = -EINVAL;
    }
    check(queue(s, 0, 300) && s.present(0) && s.drained(0) && s.held(0) == 2 &&
              logged("FAIL kms: the page flip on DSI-2 (the top screen) was refused: Invalid argument"),
          "thread: a refused flip named by the thread, its buffer still held");
    int64_t t = 0;
    check(s.shown_time(0, top, &t) && t == kms::Screens::kNotShown, "thread: its frame never shown");
    {
      Guard lock(g_mu);
      g.flip_result = 0;
    }
    check(!s.present(0) && settle(s) && flips().size() == 1,
          "thread: the next present fails, and its own flip goes out");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "thread: clean after a refusal");
  }
  {
    // A release before the held flip's time: taken back, never shown, never submitted.
    kms::Screens s;
    begin(s);
    const uint64_t top = s.next_frame(0);
    queue(s, 0, 10000000000), s.present(0);
    s.release(0);
    int64_t t = 0;
    check(flips().empty() && s.held(0) == 0 && s.shown_time(0, top, &t) &&
              t == kms::Screens::kNotShown,
          "thread: a release takes the held flip back, its frame never shown");
    s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos, "thread: clean after a release");
  }
  {
    // The events cannot be read: named by the thread, the present behind the flip in flight
    // fails, and the release still gives everything back.
    kms::Screens s;
    begin(s);
    {
      Guard lock(g_mu);
      g.event_error = -EIO;
    }
    s.present(0);
    s.drained(0);
    check(!(s.present(0) && s.present(0)) &&
              logged("FAIL kms: reading the DRM events failed: "),
          "thread: a failed read of the events fails the present, by name");
    s.release(0), s.release(1);
    check(g.locked.empty() && g.order.find('?') == std::string::npos,
          "thread: clean after a failed read");
  }
}

int main() {
  test_choose();
  test_present();
  test_edges();
  test_paired();
  test_paired_edges();
  test_thread();
  test_ledger();
  if (g_fail != 0) {
    printf("FAIL linux_kms: %d checks\n", g_fail);
    return 1;
  }
  printf("PASS linux_kms\n");
  return 0;
}
