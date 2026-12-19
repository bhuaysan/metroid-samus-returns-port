// The panels of msr-linux: which DRM connector shows which 3DS screen, on which CRTC and in
// which mode, and the presents to them by KMS page flips. The logic here sees the device only
// through Ops - on the device drm_ops.cpp over libdrm and libgbm, in the host tests a fake
// (tests/app/t_linux_kms.cpp) - so that the choice, the order of the mode set and the flips and
// every refusal run on the host.
//
// The present of one panel (Screens::present, after eglSwapBuffers on its GBM surface): the
// panel's last flip is waited for (its DRM event), the surface's new front buffer is locked and
// made a framebuffer, and that buffer is scanned out - by a mode set on the panel's first present
// (drmModeSetCrtc), then by a page flip (drmModePageFlip with DRM_MODE_PAGE_FLIP_EVENT; its
// event read by drmHandleEvent). A buffer goes back to the surface once the flip that replaced it
// on the panel has completed: at most three of a surface's buffers are held - the one scanned
// out, the one queued, the one being drawn. With the flip thread (kFlipThread, msr-linux's
// default) a present does not wait for the flip in flight: its flip is held behind that one, so a
// fourth buffer is in use (scanned out, in flight, held, being drawn), and the present waits only
// while a flip is still held behind the one in flight.
// ASSUMPTION: a GBM surface has four buffers; flips if a run logs "FAIL kms: no front buffer" or
// EGL refuses a swap with EGL_BAD_ALLOC.
#ifndef APP_LINUX_KMS_H
#define APP_LINUX_KMS_H

#include <stddef.h>
#include <stdint.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace ledger {
class Ledger;
}

namespace kms {

constexpr int kMaxModes = 32, kMaxCrtcs = 8, kMaxConnectors = 16;

struct Mode {
  uint32_t width, height, vrefresh;
  bool preferred;  // DRM_MODE_TYPE_PREFERRED
  // struct drm_mode_modeinfo's timing: the pixel clock in kHz, the horizontal and vertical totals;
  // 0 when not known.
  uint32_t clock_khz, htotal, vtotal;
};

// The mode's frame duration and its vertical blanking interval in ns, from its timing: a frame is
// htotal x vtotal pixel clocks, its blanking the (vtotal - vdisplay) lines below the picture.
// Without a timing the frame is 1 / vrefresh and the blanking 0; 0 when neither is known.
int64_t frame_ns(const Mode& m);
int64_t vblank_ns(const Mode& m);

// A connector as the device lists it.
struct Connector {
  uint32_t id;
  // The connector type's name, '-', its type id ("DSI-1"): the kernel's sysfs name
  // /sys/class/drm/card0-DSI-1 without the card.
  char name[32];
  bool connected;
  int modes;
  Mode mode[kMaxModes];
  uint32_t possible_crtcs;  // bit k: the device's k-th CRTC (the union over its encoders)
  int current_crtc;         // the index of the CRTC it is driven by now, -1 none
};

// A panel and how it is driven: the connector (its index in the list and id), the mode (its index
// in the connector's list), the CRTC (its index and id).
struct Panel {
  int connector;
  uint32_t connector_id;
  int mode;
  uint32_t width, height, vrefresh;
  int64_t frame_ns, vblank_ns;  // frame_ns(), vblank_ns() of the mode
  int crtc;
  uint32_t crtc_id;
  char name[32];
};

// "card0-DSI-1" -> "DSI-1": a name given as the kernel's sysfs name is taken without its card.
const char* strip_card(const char* name);

// The panels of the top (0) and the bottom (1) screen: the connectors named `names` (with or
// without "cardN-"), connected, each in its preferred mode (else its first), each on a CRTC of its
// own - the one that drives it now when it may, else the first free one it may use. False with
// `err` naming what is missing (a connector, a connection, a mode, a free CRTC).
bool choose(const Connector* c, int n, const uint32_t* crtc_ids, int ncrtc,
            const char* const names[2], Panel out[2], char* err, size_t err_size);

// The device: libdrm and libgbm on the device (drm_ops.cpp), a fake in the tests. `ctx` is passed
// back to each call. Results: 0 or a negative errno.
struct Ops {
  void* ctx;
  // A GBM surface of w x h in `format` (a DRM fourcc) for scan-out and rendering; null if none.
  void* (*surface_create)(void* ctx, uint32_t w, uint32_t h, uint32_t format);
  void (*surface_destroy)(void* ctx, void* surface);
  // The surface's buffer last swapped (gbm_surface_lock_front_buffer); null if none.
  void* (*lock_front)(void* ctx, void* surface);
  void (*release)(void* ctx, void* surface, void* bo);  // gbm_surface_release_buffer
  // A framebuffer for `bo` (made once per buffer, removed with it).
  int (*framebuffer)(void* ctx, void* bo, uint32_t* fb);
  // Scans out `fb` on the panel: its CRTC, its connector, its mode.
  int (*set_crtc)(void* ctx, const Panel& p, uint32_t fb);
  // Queues `fb` on the CRTC at its next vertical blank; when that flip has completed, an event
  // carries `data` back with the vblank's time and sequence (wait_event calls
  // Screens::flipped(data, tv_sec, tv_usec, sequence)).
  int (*page_flip)(void* ctx, uint32_t crtc_id, uint32_t fb, void* data);
  // Waits up to timeout_ms for the device's events and handles them: 1 handled, 0 none came.
  int (*wait_event)(void* ctx, int timeout_ms);
  // DRM_CAP_TIMESTAMP_MONOTONIC: 1 the events' times are CLOCK_MONOTONIC, 0 CLOCK_REALTIME, or a
  // negative errno.
  int (*timestamp_monotonic)(void* ctx);
  // CLOCK_MONOTONIC now, in ns; and a sleep until CLOCK_MONOTONIC time t (ns).
  int64_t (*now)(void* ctx);
  void (*sleep_until)(void* ctx, int64_t t);
};

// The two panels' surfaces and presents. The platform calls it on the core's present lock only
// (app_core.h: window_surface, swap, release_window), and its display clock on the render thread
// (app_core.h: frame_times_on .. present_at), which holds that lock at a present. With kFlipThread
// a thread of its own submits the held flips; the panels' state is then shared with it under mu_.
// Every GBM call and every read of the device's events stays on the calling (render) thread: the
// flip thread only sleeps, reads the clock and submits page flips.
//
// The display clock (app_core.h "The display's clock", on Linux; platform_linux.cpp): each swap
// presented on a panel is a frame, numbered from 1 per surface. Its present time is its flip's
// event time: the kernel reports a completed flip in a vblank event whose time, with
// DRM_CAP_TIMESTAMP_MONOTONIC 1, is CLOCK_MONOTONIC, at the start of the next frame's scanout.
// A frame shown by a mode set (a surface's first) has no event: its time is not known. A frame
// not queued (a refused flip, no buffer) was never shown.
//
// The queue (compositor_timing, present_at): KMS has no presentation-time queue here, so a flip
// is held: the core chooses a refresh T on the grid of the panel's last flip event and the mode's
// frame duration, asks for "shown no earlier than" T - period / 2, and the flip is submitted at
// that time, so it is taken at the vblank that ends at T. Mid-frame leaves half a period of the
// grid's error on either side. The deadline the core keeps its queue margin from is the start of
// that vblank (T less the mode's blanking), and the "composite to present" latency is the
// blanking.
// ASSUMPTION: a flip submitted, its rendering complete, before the start of a vblank is shown at
// the end of that vblank; flips if a run's MEASURE line counts queued pictures "later" while the
// GPU's work is done well within the queue margin (the driver latches later, or waits longer).
// ASSUMPTION: the panel refreshes every frame_ns() of its mode, to well under a tenth of a period
// over the few periods since its last flip event; flips if the WINDOW lines' refresh period
// differs from the mode's frame duration by more than 0.04 ms.
class Screens {
 public:
  // A flip not completed within this is a display that has gone: the present fails by name.
  // ASSUMPTION: a queued flip completes at the panel's next vertical blank (about 17 ms at
  // 60 Hz); flips if a working panel's flip is reported late by more than this.
  static constexpr int kFlipTimeoutMs = 1000;
  // The longest a flip is held for its refresh. The core queues a picture at most a few refreshes
  // ahead (app.cpp picture_refresh: the cadence's spacing, at most one picture waits);
  // ASSUMPTION: no queued refresh lies more than 100 ms ahead; flips if a run logs
  // "held ... cut to 100 ms".
  static constexpr int64_t kMaxHoldNs = 100000000;
  // A frame's present time not known yet (its flip queued) and never shown: app_core.h's
  // kStampPending and kStampInvalid.
  static constexpr int64_t kPending = -2, kNotShown = -1;
  static constexpr int kHistory = 64;  // frames whose time is kept per panel

  // How a held flip waits for its time (msr-linux --flip): kFlipEach holds it in its own
  // present, so the bottom's present - and its refresh, chosen after the top's hold - comes only
  // after the top's hold; kFlipPaired keeps the top's held flip ready and submits both panels'
  // held flips in the bottom's present, each at its own time, earliest first.
  // ASSUMPTION: the core presents the top, then the bottom, in one go on its present lock
  // (app.cpp's render loop, `for (int i = 0; i < 2 ...) present(...)`); flips if a run logs "kms: a
  // held flip on ... waited for the next present" (the top's flip then goes out one present late).
  // kFlipThread (--flip 2): every flip is handed to the flip thread, which submits each panel's
  // held flip at its time once the panel's flip in flight has completed, earliest first, and
  // reads the device's events; the present returns at once, and the render thread waits at the
  // panel's next present only while that flip is still held behind one in flight.
  // ASSUMPTION: the flip thread wakes within a few ms of a held flip's time (it runs at nice
  // kFlipNice on any core); flips if a --flip 2 run counts more queued pictures "later" than a
  // --flip 1 run of the same replay.
  static constexpr int kFlipEach = 0, kFlipPaired = 1, kFlipThread = 2;
  static constexpr int kFlipNice = -16;  // app.cpp kRunNice, the render thread's own
  // kFlipThread: the longest the flip thread reads the device's events in one go, so that a flip
  // handed over meanwhile is submitted at most this late. A held flip is due half a refresh
  // (8.3 ms at 60 Hz) before the refresh it is for (app.cpp queue_picture).
  static constexpr int kEventSliceMs = 2;
  Screens() = default;
  Screens(const Screens&) = delete;
  Screens& operator=(const Screens&) = delete;
  ~Screens();
  void open(const Ops& ops, const Panel panels[2], int flip = kFlipPaired);
  // Panel i's GBM surface in `format` (the EGL config's EGL_NATIVE_VISUAL_ID); null, logged,
  // when none can be made. Made once until release(i). A new surface's frames count from 1.
  void* surface(int i, uint32_t format);
  // Shows the buffer just swapped on panel i's surface; false, logged by name, when it cannot.
  // With kFlipPaired a held flip of the top returns at once, its buffer ready; the bottom's present
  // (or the top's next one, if the bottom's never came) submits it. A present that submits another
  // panel's held flip fails too when that flip is refused (logged with that panel's name).
  // With kFlipThread a held flip that the flip thread found refused fails the panel's next
  // present (logged by the flip thread with the panel's name), its buffer given back there.
  bool present(int i);
  // Panel i's surface is gone (its EGL surface was destroyed): the flip in flight is waited for,
  // every buffer released, the surface destroyed; the next surface sets the mode again.
  void release(int i);
  // The event of a flip queued with `data`: the vblank's time and sequence.
  static void flipped(void* data, uint32_t tv_sec, uint32_t tv_usec, uint32_t sequence);

  // --- The display clock --------------------------------------------------------------------
  // Whether the device's event times are CLOCK_MONOTONIC (Ops::timestamp_monotonic): 1 yes,
  // 0 no (CLOCK_REALTIME), a negative errno when it cannot be asked.
  // The ledger the device's waiting calls are timed into (ledger.h); null: none.
  void set_ledger(ledger::Ledger* l) { ledger_ = l; }
  int monotonic() const { return ops_.timestamp_monotonic(ops_.ctx); }
  // The number of the next frame presented on panel i.
  uint64_t next_frame(int i) const { return state_[i].next_id; }
  // Frame `id`'s present time on panel i: a CLOCK_MONOTONIC time, kPending or kNotShown. False
  // when it is not known: past kHistory frames, not presented yet, shown by a mode set, or its
  // event's time refused (not after the panel's previous one).
  bool shown_time(int i, uint64_t id, int64_t* t) const;
  // Panel i's timing for the next picture, app_core.h compositor_timing's v[3]: the next start of
  // a vblank (the deadline), the frame duration (the interval), the blanking (the latency). v[0]
  // is 0 when no flip event has given the panel's grid yet; present_at is then refused. False
  // when the mode has no frame duration.
  bool timing(int i, int64_t v[3]);
  // The next present on panel i is held until `t` (CLOCK_MONOTONIC ns) before its flip is
  // submitted, at most kMaxHoldNs. False (nothing held) when the last timing() had no grid.
  bool present_at(int i, int64_t t);

  // For the tests: how many buffers panel i holds (scanned out, queued or held ready), and its
  // mode sets.
  int held(int i) const;
  int mode_sets(int i) const { return state_[i].mode_sets; }
  // For the tests: until panel i has no held flip left to submit (kFlipThread), at most 1 s.
  bool drained(int i);

 private:
  // A frame's present time as kept: a time, kPending, kNotShown or kUnknown.
  static constexpr int64_t kUnknown = -4;
  struct Frame {
    uint64_t id;
    int64_t t;
  };
  struct State {
    Screens* owner = nullptr;
    int index = 0;
    void* surface = nullptr;
    void* shown = nullptr;    // the buffer scanned out
    void* queued = nullptr;   // the buffer of the flip in flight
    bool mode_set = false;    // the CRTC scans out this surface's buffers
    int mode_sets = 0;
    uint64_t next_id = 1;     // the next frame's number
    uint64_t queued_id = 0;   // the frame of the flip in flight
    Frame frames[kHistory] = {};  // frame k at k % kHistory
    int64_t grid = 0;         // the time of the panel's last flip event (0: none on this surface)
    bool grid_given = false;  // the last timing() gave a deadline on the grid
    int64_t due = 0;          // present_at's time for the next present (0: none)
    // kFlipPaired: a buffer locked and made a framebuffer whose flip is held until ready_due, not
    // submitted yet (its frame ready_id is kPending). Only while nothing is queued on the panel:
    // its previous flip was waited for before the buffer was locked.
    void* ready = nullptr;
    uint32_t ready_fb = 0;
    uint64_t ready_id = 0;
    int64_t ready_due = 0;
    // kFlipThread: a held flip's buffer whose flip the flip thread found refused; given back, and
    // the present failed, by the panel's next present (or its release).
    void* refused = nullptr;
    // kFlipThread: when the held flip is due on the real clock (ready_due, as the flip thread
    // waits for it), and the buffers completed flips took off the panel, until the render thread
    // gives them back (give_back; at most one a flip, two between presents).
    std::chrono::steady_clock::time_point ready_at;
    void* gone[4] = {};
    int gones = 0;
    bool refused_logged = false, cut_logged = false, late_logged = false;
  };
  using Lock = std::unique_lock<std::mutex>;
  void record(State& st, uint64_t id, int64_t t);
  bool wait_flip(Lock& l, int i);
  bool wait_thread(Lock& l, int i, bool flight);
  void give_back(State& st);
  bool present_one(Lock& l, int i, int64_t due);
  bool submit_ready();
  void flip_loop();
  void stop_thread();
  // The device's calls that can wait, each timed as its own part of ledger_ (kms.cpp).
  void hold_until(int64_t t);
  int wait_event(int timeout_ms);
  void* lock_front(void* surface);
  void release_bo(void* surface, void* bo);
  int framebuffer(void* bo, uint32_t* fb);
  int set_crtc(const Panel& p, uint32_t fb);
  int page_flip(uint32_t crtc_id, uint32_t fb, void* data);
  Ops ops_ = {};
  ledger::Ledger* ledger_ = nullptr;
  int flip_ = kFlipPaired;
  Panel panel_[2] = {};
  State state_[2];
  // The panels' state between the calling thread and the flip thread (kFlipThread); cv_ wakes
  // the flip thread for a new held flip and the calling thread for a held flip submitted.
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::thread flipper_;
  bool stop_ = false;
  bool events_failed_ = false;  // kFlipThread: the flip thread could not read the device's events
};

}  // namespace kms

#endif  // APP_LINUX_KMS_H
