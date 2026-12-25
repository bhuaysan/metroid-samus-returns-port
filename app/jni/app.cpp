// The app's portable core (app_core.h): one render thread that owns the one EGL context, with a
// window surface for the 3DS top screen and one for the bottom screen on the platform's displays.
// It creates the boundary file (runtime/shared/boundary.h) in the app's private storage, starts the
// 32-bit guest from the native-library directory, and for each frame the guest publishes replays
// it through runtime/pica (replay.h, Session, in this context), frees its slot, and shows the two
// screens turned as screen_shown turns them from the textures a DisplayTransfer in GL wrote
// (session_screen_texture), each centred at the largest size its surface holds (blit.h). Everything
// it reports goes through app_log (app_log.h).

// Measurement: every presented frame's time (CLOCK_MONOTONIC, after both swaps) is kept from
// warmup seconds after the first frame for measure seconds; then the frame intervals' p50/p95,
// the app's and the guest's RSS are logged, the guest is asked to stop, and the frames still in the
// ring are read so that frames read equals frames published. With profile 1 or 2 the measured
// frames' time is also split into stages (profile.h, and the app's own: the wait for a frame, the
// turn, the present, the swaps) and logged as a mean per frame; 2 also waits for the GPU (glFinish)
// before each read-back and before the swaps, so that a stage's time includes the GPU work it
// queued. Both also log the GPU time of each replayed frame's work from timer queries (GpuTimer),
// where the GPU has GL_EXT_disjoint_timer_query. The MEASURE line has the mean rate (frames shown
// per second over the window), and with profile 1 or 2 the guest is started with --measure 100:
// its own stages go to guest.log, every 100 frames ("guest: MEASURE ..."). Each interval between
// two frames shown is also split by cause (Causes: "MEASURE causes" lines), and the sound over the
// window is given ("MEASURE audio": the rate and the silence).

// Sound (audio.h): unless --ei audio 0, an AAudio stream plays the guest's audio ring, and the
// boundary is created with audio_consumer set, so the guest is paced by the stream (--ei audiohw
// sets the ring's high-water mark, 1 to 32 frames, default 8). An AUDIO line every 10 s and the END
// line give the frames read, their rate, the underruns, the stream's own xruns and the guest's
// audio timeouts and drops.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <errno.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "../../runtime/shared/boundary.h"
#include "audio.h"
#include "blit.h"
#include "interpolate.h"
#include "input.h"
#include "motion.h"
#include "fshader.h"
#include "glcompat.h"
#include "pairlink.h"
#include "pipeline_files.h"
#include "preload_keys.h"
#include "game_romfs.h"
#include "shared_save.h"
#include "private_dir.h"
#include "end_log.h"
#include "record.h"
#include "counter.h"
#include "menu.h"
#include "png_store.h"
#include "ontime.h"
#include "queue_phase.h"
#include "cbtime.h"
#include "pipeline.h"
#include "profile.h"
#include "../../runtime/shared/blocked.h"
#include "replay.h"
#include "targets.h"
#include "app_log.h"
#include "ledger.h"
#include "app_core.h"
#ifdef MSR_VULKAN
#include "vkgl.h"
#endif

extern char** environ;

namespace {

struct Options {
  char files[1024];
  char libs[1024];
  int frames, interval, warmup_s, measure_s, wait_ms, depthcheck, profile;
  int profile_off; // core::Start's: the kProfileOff* parts of the profile left out
  int pace; // core::Start's: 1 queues a new picture by its distance in guest VBlanks
  int preload; // core::Start's: 1 loads preload.keys' linked pairs before the guest starts
  uint32_t preload_limit; // read and retain the whole list even with a limit
  int preload_reserve_mb; // core::Start's: the MemAvailable the preload leaves (0: no bound)
  int audio, audio_hw; // 1 plays the audio ring; its high-water mark in frames
  int stretch;         // --ei stretch (audio::set_stretch)
  int quiet_ms; // a guest that publishes no frame for this long is ended (0: never)
  int skip; // which replayed frames go unshown (SkipRule)
  int display[2]; // the display id each screen is on (top, bottom), for the log
  char image[256], romfs[256], save[256]; // names in `files`; image "" = synthetic
  // Linux's absolute RomFS spec, "<absolute path>:<offset>:<size>" (app_core.h absolute_romfs_ok);
  // "": none. Never with `romfs`. The guest reads the file in place.
  char absolute_romfs[1300];
  // The imported game's RomFS, "<files>/game/romfs.bin:0:<size>" (game_romfs.h); its image is then
  // <files>/game/code.elf. "": none. Never with image, romfs or a packaged RomFS.
  char game_romfs[1300];
  // The imported game's shared save folder (shared_save.h): /storage/.../Samus-Returns/saves;
  // "": <files>/<save>. Only with game_romfs.
  char shared_save[1024];
// The player's language, passed as the guest's --language when it is 2 to 8 letters a-z
// (runtime/guest/title.cpp); else not passed.
  char language[16];
  char input[256]; // the guest's --input-script, a name in `files`; "" = none
  char fault[32]; // a start-up failure to force (run), "" = none
  int place; // the threads' placement for the whole run (Place)
  int stop_frame; // the guest's --stop-at-frame; 0 or less: not passed
// The replay's test hook (session_force_draw_stop): the first draw at or after that frame stops
// as one the renderer cannot draw - left out in the player's mode (MSR_PLAYER_MODE), ending the
// run otherwise; 0 or less: none.
  int pica_stop_frame;
  int lever; // the guest's --lever mask, resolved by resolve_lever; 0: not passed
  int native; // resolved by resolve_native: 1 panels' size, 2 twice theirs (targets.h)
  int interpolate;
  int smooth; // core::Start's: 1 an upscaled screen is drawn with blit.h's area filter
  int shot; // core::Start's: the guest frame from which each panel's picture is written once
  int screen_w[2], screen_h[2]; // core::Start's: the screens' sizes at native 1; 0 the default
  char state[64]; // --es state: the run starts from <files>/states/<state>; "" = from the start
// Where the savestates live: <files>/states, or Samus-Returns/states beside the shared saves
// (shared_states_path); set by the start's checks (run).
  char states[1100];
// Where a run that did not end ok leaves its log (end_log.h): <files>/logs, or
// Samus-Returns/logs beside the shared saves (shared_logs_path); "" = none (a path too long).
  char logs[1100];
  motion::Config gyro; // --ei gyro, gyrosens, gyroinvert (motion_options)
};

Options g_opt;

// Whether a profiled run's profile has part `p` (one of core::ProfileOff).
bool profile_has(int p) { return g_opt.profile != 0 && (g_opt.profile_off & p) == 0; }
pthread_t g_thread;
// Leaving the screen and coming back: pause when the activity is paused or a surface is
// destroyed, resume when it is resumed with both surfaces. The window surfaces are made, used
// and destroyed only under g_present_mu: the render thread holds it while it presents (and is
// current on them only then: between presents, and for the replay's own work, its context is
// current without a surface, EGL_KHR_surfaceless_context), and pause on the UI thread destroys
// them under it. While paused the render thread waits on g_resume_cv at the top of its frame loop
// (play, park): it reads no frame, so the guest fills the frame queue and waits there by
// itself (its audio wait too), and the sink is paused.
std::mutex g_present_mu;
std::condition_variable g_resume_cv; // with g_present_mu: !g_paused, or g_quit
bool g_paused = false; // under g_present_mu
uint32_t g_surfaces_made = 0; // under g_present_mu: +1 each time the surfaces are made
EGLConfig g_config = nullptr; // the render thread's, before g_display is set
// The run that start made last, by its number, and what ends a run that still goes on (the END
// line's `ended:`). The platform passes the number back to running, pause, resume and stop,
// so an activity that a newer one has replaced acts on nothing.
uint64_t g_run_id = 0, g_runs = 0; // the UI thread's
constexpr const char* kActivityEnded = "the activity ended";
std::atomic<const char*> g_quit_why{kActivityEnded};
// One run per start, and stop ends it and releases what it left: the render thread runs the
// run and ends with it (g_running false); the EGL surfaces and the context stay with the last
// frame on both screens, and the boundary file stays mapped (the UI thread may still write input
// into it), until stop - on the UI thread, after the join - destroys and unmaps them. So a
// second start in the same process begins with nothing of the first.
std::atomic<bool> g_quit{false}, g_running{false};
// How the run ended, in a line for the player once running is false. Written by the render
// thread before g_running goes false, read by the UI thread after. While g_ended is true it is
// also read: then both change only under g_note_mu.
char g_end_text[768] = "";
// The run has ended: running is false meanwhile, and ended gives g_end_text. Written under
// g_note_mu.
std::atomic<bool> g_ended{false};
// R3's counter of new pictures a second (counter.h): g_counter is the UI thread's toggle, read by
// the render thread at each present; g_counter_allowed is false in a measurement run (--ei
// measure, --ei profile, --es input), where R3 changes nothing. Both are set off by start: the
// counter is hidden at every run's start.
std::atomic<bool> g_counter{false}, g_counter_allowed{false};
std::atomic<int> g_counter_drawn{-1}; // the value drawn last (-1: none), for the hide's line
// Savestates: the player's chord (chord.h, input_core.cpp) leaves its save or load here for the
// render thread (boundary::kStateSave, kStateLoad; 0 none), which asks the guest for it at its
// next frame (state_step). A save goes to kQuickState; a load starts (the menu's go to their
// slot instead: the word's bits from 8 up, 1..menu::kSlots, name "slotN") a new guest and
// session from it (run). The last line about it for the player is g_note, numbered by
// g_note_seq, under g_note_mu.
std::atomic<uint32_t> g_state_want{0};
constexpr char kQuickState[] = "quick";
std::mutex g_note_mu;
char g_note[300] = "";
uint32_t g_note_seq = 0, g_note_shown = 0; // g_note_shown: the UI thread's
// The in-game menu (menu.h). g_menu_open is set by the input thread's menu key (core::
// menu_toggle) and cleared by the render thread when the menu closes; while it is set the render
// thread stays in menu_hold() at the top of its frame loop and takes the input thread's keys
// from g_menu_keys (under g_menu_mu, woken by g_menu_cv). g_menu_ready: the run has shown a
// picture the menu can stand on. g_menu is the render thread's, but for start(), which fills
// its settings before the thread exists.
std::atomic<bool> g_menu_open{false}, g_menu_ready{false};
std::mutex g_menu_mu;
std::condition_variable g_menu_cv;
int g_menu_keys[16];
int g_menu_nkeys = 0; // under g_menu_mu
menu::State g_menu;
int g_menu_render_now = 0; // the menu::kRenderList entry this run renders at; -1 none of them
int g_menu_language_now = 0; // menu::Settings::language as this run started with it
constexpr const char* kMenuQuit = "the player ended the game from the menu";
// A line shown over the game for kToastNs after a savestate's answer or a left-out draw (the
// render thread's).
constexpr uint64_t kToastNs = 2500000000ull;
char g_toast[64] = "";
uint64_t g_toast_until = 0;
uint32_t g_toast_seq = 0;
bool g_thread_live = false; // the UI thread's: g_thread is to be joined
EGLDisplay g_display = EGL_NO_DISPLAY;
EGLContext g_context = EGL_NO_CONTEXT;
EGLSurface g_surface[2] = {EGL_NO_SURFACE, EGL_NO_SURFACE};
boundary::Map g_boundary;

uint64_t now_ns() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

// The calling thread's CPU time in ns (CLOCK_THREAD_CPUTIME_ID, clock_gettime(2)).
uint64_t cpu_ns() {
  struct timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

// The present's parts per screen, in a measured run (--ei profile 1 or 2, the measure window;
// the MEASURE present line): wall time (CLOCK_MONOTONIC) and the render thread's CPU time of
// (a) the make-current and the first clear, (b) the blit (and
// R3's counter), (c) eglSwapBuffers, and the rest of present (the display clock's queries, a
// new surface's placement); the presents, and of them those that show the picture the screen's
// last present showed (the replay's count of that screen's changes, replay.h
// session_screen_changes_of, equal at both, on the same surface); per frame the make-current
// without a surface after both screens.
struct PresentCount {
  enum : int { kDequeue, kBlit, kSwap, kOther, kParts };
  struct Screen {
    uint64_t presents = 0, same = 0;
    uint64_t wall[kParts] = {}, cpu[kParts] = {};
  } screen[2];
  uint64_t frames = 0, release_wall = 0, release_cpu = 0;
};

// VmRSS of a process in kB, from /proc/<pid>/status; -1 when unreadable.
long rss_kb(pid_t pid) {
  char path[64], line[256];
  snprintf(path, sizeof path, "/proc/%d/status", int(pid));
  FILE* f = fopen(path, "r");
  long kb = -1;
  while (f != nullptr && fgets(line, sizeof line, f) != nullptr)
    if (strncmp(line, "VmRSS:", 6) == 0) kb = strtol(line + 6, nullptr, 10);
  if (f != nullptr) fclose(f);
  return kb;
}

// how long threads were runnable but waited for a CPU - the
// second field of a thread's schedstat file, "time spent waiting on a runqueue (in nanoseconds)"
// (/proc/<pid>/schedstat; a thread's own
// is /proc/<pid>/task/<tid>/schedstat). Read in a measured run only (--ei profile), once per frame
// shown: the render thread's and the guest's threads' (its main thread, tid = pid, apart). The
// files stay open and are read again from offset 0 (pread). Each thread's growth since it was
// first seen is summed, so a thread that ends keeps what it had; the guest's task directory is
// scanned again once a second (play, with each WINDOW line) for threads started since.
// ASSUMPTION: the target kernel has the schedstat files; flips if the LATE lines give -1 for the
// waits (then nothing is summed and the start line says so).
struct Sched {
  static constexpr int kThreads = 32;
  struct Thread {
    int tid = 0, fd = -1;
    uint64_t last = 0;
  };
  Thread render, guest[kThreads];
  int n = 0;
  pid_t pid = -1;
  bool usable = false;
  uint64_t render_ns = 0, main_ns = 0, all_ns = 0; // growth since each was first seen, summed
  static bool read(int fd, uint64_t* wait) {
    char b[96];
    const ssize_t got = pread(fd, b, sizeof b - 1, 0);
    if (got <= 0) return false;
    b[got] = '\0';
    char* e = nullptr;
    strtoull(b, &e, 10);
    if (e == b || *e != ' ') return false;
    *wait = strtoull(e + 1, nullptr, 10);
    return true;
  }
  static bool open_thread(Thread* t, int owner, int tid) {
    char path[80];
    snprintf(path, sizeof path, "/proc/%d/task/%d/schedstat", owner, tid);
    t->tid = tid;
    t->fd = open(path, O_RDONLY | O_CLOEXEC);
    if (t->fd >= 0 && read(t->fd, &t->last)) return true;
    if (t->fd >= 0) close(t->fd);
    t->fd = -1;
    return false;
  }
  static uint64_t grow(Thread* t) {
    uint64_t w = 0;
    if (t->fd < 0) return 0;
    if (!read(t->fd, &w)) { // the thread has ended
      close(t->fd);
      t->fd = -1;
      return 0;
    }
    const uint64_t d = w > t->last ? w - t->last : 0;
    t->last = w;
    return d;
  }
  void start(pid_t guest_pid) {
    stop();
    pid = guest_pid;
    render_ns = main_ns = all_ns = 0;
    usable = open_thread(&render, int(getpid()), int(gettid()));
    scan();
    LOG("LATE: run-queue waits %s (render thread, %d guest threads)",
        usable ? "read from schedstat" : "not readable: printed as -1", n);
  }
  void scan() {
    if (!usable || pid <= 0) return;
    char dir[64];
    snprintf(dir, sizeof dir, "/proc/%d/task", int(pid));
    DIR* d = opendir(dir);
    if (d == nullptr) return;
    while (const dirent* e = readdir(d)) {
      if (e->d_name[0] < '0' || e->d_name[0] > '9' || n >= kThreads) continue;
      const int tid = atoi(e->d_name);
      bool known = false;
      for (int i = 0; i < n && !known; ++i) known = guest[i].tid == tid;
      if (!known && open_thread(&guest[n], int(pid), tid)) ++n;
    }
    closedir(d);
  }
  void sample() {
    if (!usable) return;
    render_ns += grow(&render);
    for (int i = 0; i < n; ++i) {
      const uint64_t d = grow(&guest[i]);
      all_ns += d;
      if (guest[i].tid == int(pid)) main_ns += d;
    }
  }
  void stop() {
    if (render.fd >= 0) close(render.fd);
    render.fd = -1;
    for (int i = 0; i < n; ++i)
      if (guest[i].fd >= 0) close(guest[i].fd), guest[i].fd = -1;
    n = 0;
    usable = false;
  }
};

// the render thread's work and the run-queue waits, summed from
// the measure window's start (play, measured runs only). A late picture's interval is the
// difference between the sums at its own present and at the one before it on its screen.
struct LateAcc {
  uint64_t parse = 0, draw = 0, rest = 0; // the replay: parse, the draws, its other stages
  uint64_t present = 0, swap = 0, buffer = 0; // the presents, without the swaps and buffer waits
  uint64_t queries = 0, query_ns = 0; // the count path's glGetQueryObjectuiv (profile.h)
  uint64_t render = 0, main = 0, all = 0; // run-queue waits (Sched)
  LateAcc minus(const LateAcc& b) const {
    LateAcc d;
    d.parse = parse - b.parse, d.draw = draw - b.draw, d.rest = rest - b.rest;
    d.present = present - b.present, d.swap = swap - b.swap, d.buffer = buffer - b.buffer;
    d.queries = queries - b.queries, d.query_ns = query_ns - b.query_ns;
    d.render = render - b.render, d.main = main - b.main, d.all = all - b.all;
    return d;
  }
};

// A name the extras give must name a file in the app's own files directory: not empty, no '/',
// not "." or "..".
bool plain_name(const char* s, size_t n) {
  return n > 0 && memchr(s, '/', n) == nullptr && !(n == 1 && s[0] == '.') &&
         !(n == 2 && s[0] == '.' && s[1] == '.');
}

GLuint compile(GLenum kind, const char* text) {
  const GLuint s = glCreateShader(kind);
  glShaderSource(s, 1, &text, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) LOG("FAIL blit shader does not compile");
  return s;
}

struct Screen {
  interpolate::History history;
  bool after_middle = false;
  EGLint width = 0, height = 0;
  int x = 0, y = 0, w = 0, h = 0; // where the image goes
  bool placed = false;
  uint32_t made = 0; // the g_surfaces_made it was placed on (a new surface is placed again)
  uint32_t tex_w = 0, tex_h = 0; // the image size it was placed for (another size is placed again)
};

// Under g_present_mu: makes the window surfaces that are missing from the windows there are
// (the render thread at its start, resume). False, logged, when one cannot be made.
bool make_surfaces() {
  bool ok = true;
  for (int i = 0; i < 2; ++i) {
    if (g_surface[i] != EGL_NO_SURFACE || !platform::has_window(i)) continue;
#ifdef MSR_VULKAN
    vkgl::pair_swaps(i == 0 && g_opt.interpolate);
#endif
    g_surface[i] = platform::window_surface(i, g_display, g_config);
#ifdef MSR_VULKAN
    vkgl::pair_swaps(false);
#endif
    if (g_surface[i] == EGL_NO_SURFACE) {
      LOG("FAIL EGL: no window surface for the %s screen: error 0x%x", i == 0 ? "top" : "bottom",
          eglGetError());
      ok = false;
    }
  }
  ++g_surfaces_made;
  return ok && g_surface[0] != EGL_NO_SURFACE && g_surface[1] != EGL_NO_SURFACE;
}

// Under g_present_mu, on the UI thread: destroys the window surfaces (current on no thread: the
// render thread is current on them only while it holds the lock) and releases the windows.
void drop_surfaces() {
  for (int i = 0; i < 2; ++i) {
    if (g_surface[i] != EGL_NO_SURFACE) eglDestroySurface(g_display, g_surface[i]);
    g_surface[i] = EGL_NO_SURFACE;
    platform::release_window(i);
  }
}

// When each new picture reached the display, from the display's own clock instead of the render
// thread's. The platform's display clock (app_core.h) exposes EGL frame timestamps per swapped
// frame: the present time when it starts to scan out, pending while that may still happen, or
// invalid when it never did. Collection is enabled per surface, a frame is named before its swap,
// and the implementation keeps a limited history. The MEASURE pictures line counts the intervals
// between the present times of the new pictures on each screen's display.
// ASSUMPTION: the present times are CLOCK_MONOTONIC nanoseconds; flips if an interval between new
// pictures is far from a whole number of refreshes.
} // namespace

// The refresh a new picture is queued for, on the display's own clock. Each new picture goes to
// the refresh `spacing` (2; 1 with the guest's divider lever, kGuestLeverDivider1) after the
// refresh the last one was queued for (`last`; 0: none since the surface was made), so a game
// that draws every second guest frame shows each picture for two refreshes whatever the audio
// callbacks that release the guest do to the moment it is ready - one picture of latency. A
// picture not ready in time for that refresh goes to the first refresh it can reach (late), and
// the cadence goes on from there. One that comes so early that the last one would not be on the
// panel yet by the first refresh it can reach goes two refreshes after that first one, or one
// after the last if that is later: at most one picture waits. The first refresh it can reach:
// the compositor's next composition at least `margin` from `now`, advanced by `period` while it
// is nearer, plus `latency`. The refreshes are whole periods from that one, so a `last` a little
// off the compositor's grid is taken to its nearest refresh. All times CLOCK_MONOTONIC ns;
// returns 0 when `period` is not positive (no queueing). Outside the anonymous namespace so that
// tests/app/t_app.cpp checks it case by case (present-queue).
// ASSUMPTION: a composition starting kQueueMarginNs (4 ms) after the swap still takes the picture
// (its GPU work done) at the 1x rendering and at --ei native 1; flips if a run there shows pictures
// later than queued.
constexpr int64_t kQueueMarginNs = 4000000;
// ASSUMPTION: at --ei native 2 the top's GPU work finishes in time for a composition 11 ms after
// the swap; flips if a run at native 2 shows pictures later than queued.
constexpr int64_t kQueueMarginTwiceNs = 11000000;
// The margin for the rendering mode `native` (--ei native). Outside the anonymous namespace so that
// tests/app/t_app.cpp checks it (present-queue).
int64_t queue_margin(int native) { return native == 2 ? kQueueMarginTwiceNs : kQueueMarginNs; }
// The RG DS replay (#354) spent about half a refresh on the GPU at 1x.
// Leave some headroom for the midpoint and keep the larger scaled margin.
int64_t picture_margin(int native, bool paired, int64_t period) {
  if (!paired) return queue_margin(native);
  const int64_t lead = native == 0 ? period * 2 / 3 : period + period / 2;
  return std::max(queue_margin(native), lead);
}
int64_t picture_refresh(int64_t last, int64_t now, int64_t deadline, int64_t latency,
                        int64_t period, int64_t spacing, int64_t margin) {
  if (period <= 0) return 0;
  if (deadline < now + margin)
    deadline += ((now + margin - deadline + period - 1) / period) * period;
  const int64_t earliest = deadline + latency;
  if (last == 0) return earliest;
// Refreshes from `earliest`, rounded to the nearest (floor of x + 1/2 also for negative x).
  const auto refreshes = [&](int64_t t) {
    const int64_t x = t - earliest + period / 2;
    return x >= 0 ? x / period : -((-x + period - 1) / period);
  };
  int64_t k = refreshes(last + spacing * period);
  if (k <= 0) return earliest; // late, or just in time
  if (k > spacing) k = std::max<int64_t>(spacing, refreshes(last) + 1);
  return earliest + k * period;
}
// The guest's lever bit 2 (runtime/hle/ipc.h kLeverDivider1) makes the game draw every VBlank;
// its pictures are then queued one refresh apart.
constexpr unsigned kGuestLeverDivider1 = 1u << 2;
int64_t picture_spacing(unsigned lever) { return (lever & kGuestLeverDivider1) != 0 ? 1 : 2; }
// The spacing of one new picture with Start::pace 1: its distance in guest VBlanks from the
// picture queued before it on its screen (`distance`, the frames between them: one frame record
// per VBlank pair, ontime.h), when that is 1 to 3; else `spacing` (the cadence's, above). A
// picture is on time when its interval in refreshes equals that distance; a distance of
// ontime::kPauseVBlanks or more is a load pause, left out there, so it keeps the cadence here.
// Outside the anonymous namespace so that tests/app/t_app.cpp checks it (present-queue).
int64_t vblank_spacing(int64_t spacing, int64_t distance) {
  return distance >= 1 && distance < ontime::kPauseVBlanks ? distance : spacing;
}
// The guest's lever bit 3 (runtime/hle/ipc.h kLeverPanel) marks the panel lever: the top is then
// drawn on its whole surface (blit.h fill), assuming the guest widened the game's view to 4:3
// squashed into the top screen's 5:3 frame. One switch for both halves, so neither comes alone.
// ASSUMPTION: the 3DS top screen is 5:3 (400x240) and the target panel is 4:3 (640x480), and
// the guest's panel lever changes its view to 4:3 inside that 5:3 frame; flips if the panel's
// aspect or the guest's lever output differs.
constexpr unsigned kGuestLeverPanel = 1u << 3;
bool top_fills_panel(unsigned lever) { return (lever & kGuestLeverPanel) != 0; }
// The default lever is 0: this port does not implement the guest's divider 1 or panel levers,
// so the guest refuses either bit by name and the app does not pass one by default. An extra
// given (0 included) replaces the default whole.
int resolve_lever(int given, bool = false) { return given < 0 ? 0 : given; }
// Not given (-1) is 2x: msr-linux's default. The app's own default is Settings.java's and arrives
// as a value.
int resolve_native(int given) { return given < 0 ? 2 : given; }

// Which of `n` EGL configs, given as their R, G, B and A sizes in eglChooseConfig's order, the
// window surfaces use: the first with 8-bit R, G and B and no alpha, else the first with 8-bit R,
// G, B and A; -1 when there is none (the run then ends at its start, "FAIL EGL"). The display's
// configs are tried with no alpha first; nothing reads the window's alpha (present() clears and
// blits with blending off, writing alpha 1, blit.h).
// ASSUMPTION: the display planes take opaque 8-bit buffers best and not 10-bit ones; flips if a
// device report shows our 8/8/8/0 layers composed on the GPU or a 10/10/10/2 one by the display.
int pick_window_config(const EGLint (*rgba)[4], int n) {
  for (const EGLint alpha : {0, 8})
    for (int i = 0; i < n; ++i)
      if (rgba[i][0] == 8 && rgba[i][1] == 8 && rgba[i][2] == 8 && rgba[i][3] == alpha) return i;
  return -1;
}

// Why a queued picture reached the display later than its queued refresh `target`, sorted into
// the first of these that holds, checked in this order:
//   1 (a) our rendering completed after the composition it was queued for (q = target - latency);
//   2 (b) rendered before q, but latched more than half a period after q (the compositor did not
//         take it at q);
//   3 (c) latched in time, composed on the GPU, and that work finished after `target`;
//   4 (d) its first composition started in time (by q + period / 2) and its GPU work, if any, in
//         time, but the display showed it later;
//   5 (e) none of these: latched in time but first composed late;
//   6 undecided: a time a check needs is not known (not supported, pending or not read).
// 0: not late (shown by target + period / 2), not queued (target 0) or not shown.
// `t`: [0] rendering complete, [1] latch, [2] first composition start, [3] its GPU finished, [4]
// display present; each a CLOCK_MONOTONIC time, or -1 (did not occur), -2 (pending) or -3 (not
// supported). A GPU-finished time of zero or -1 both mean composition by the display.
// `*delay` gets the decisive delay: (a) completion - q, (b) latch - q, (c) GPU finished - target,
// (d) and (e) present - target.
// ASSUMPTION: a composition's GPU work must finish by the refresh it was started for (`target`)
// to be shown there; flips if on a device (c) pictures finish close before `target` and (d) is
// large (the display needs its buffer earlier than the refresh).
int late_cause(int64_t target, int64_t latency, int64_t period, const int64_t t[5],
               int64_t* delay) {
  *delay = 0;
  if (target == 0 || t[4] < 0 || t[4] <= target + period / 2) return 0;
  const int64_t q = target - latency;
  if (t[0] < 0) return 6;
  if (t[0] > q) return *delay = t[0] - q, 1;
  if (t[1] < 0) return 6;
  if (t[1] > q + period / 2) return *delay = t[1] - q, 2;
  if (t[3] < -1) return 6;
  if (t[3] > 0 && t[3] > target) return *delay = t[3] - target, 3;
  if (t[2] < 0) return 6;
  *delay = t[4] - target;
  return t[2] <= q + period / 2 ? 4 : 5;
}

namespace {

// ASSUMPTION: the platform's display clock exposes EGL_ANDROID_get_frame_timestamps' tokens and
// queries (present time, rendering complete, latch, first and last composition start, composition
// GPU finished) and EGL_ANDROID_presentation_time as app_core.h describes; flips if a device
// reports a different token or query result.
struct DisplayClock {
  // The times a picture has (platform::Stamp, app_core.h).
  static constexpr platform::Stamp kDisplayPresentTime = platform::kDisplayPresentTime,
                                   kRenderingComplete = platform::kRenderingComplete;
  static constexpr int64_t kUnsupported = -3; // late_cause's "not supported"
  // The compositor's times read per picture (compose()), in late_cause's order with the last
  // composition start after it.
  static constexpr platform::Stamp kComposeNames[6] = {
      platform::kRenderingComplete, platform::kLatch, platform::kFirstCompositionStart,
      platform::kCompositionGpuFinished, platform::kDisplayPresentTime,
      platform::kLastCompositionStart};
  static constexpr int kCauseBins = 500; // late_cause's delays: 0.1 ms steps up to 50 ms
  static constexpr int64_t kPending = platform::kStampPending, kInvalid = platform::kStampInvalid;
  // ASSUMPTION: the target panel refreshes at 60 Hz (16666667 ns); flips if its measured refresh
  // period differs from a whole period by more than a hundredth of a period over 4 periods.
  static constexpr int64_t kRefresh = 16666667;
  static constexpr int kRing = 32; // pictures of a screen whose present time is not known yet
  // GPU completion and receipt-to-display histograms in 0.1 ms steps.
  // Leave room for paired originals above 100 ms in the RG DS replay (#354).
  static constexpr int kDoneBins = 2000; // the last bin includes everything above 200 ms
  static constexpr int64_t kDoneBin = 100000;
  bool usable = false; // the platform's per-picture times (platform::display_times)
  bool late = false; // they are told only after later presents (platform::DisplayTimes::late)
  // New pictures are queued (picture_refresh) when the compositor's timing and the platform's
  // presentation time are there and the swap interval is 1. The time given to the presentation
  // time is half a period before the refresh chosen, so the picture is not shown at the refresh
  // before and is shown at the first one from that time on its buffer is ready for.
  // ASSUMPTION: the compositor shows a buffer at the first refresh whose present time is at or
  // after its presentation time; flips if a run's "earlier than queued" count is not 0.
  bool queue = false;
  struct Picture {
    uint64_t id;
    int64_t target; // the refresh it was queued for; 0: not queued
    uint32_t frame; // its frame (guest VBlank pairs before it)
    uint32_t gap; // guest VBlanks since the game's own new picture before it
    // Its frame's receive by the app and publish by the guest (CLOCK_MONOTONIC ns), the screen's
    // composite-to-present latency at its swap, and its interval (fill()).
    uint64_t recv, pub;
    int64_t latency;
    LateAcc d;
    int64_t swap; // when its swap was called (CLOCK_MONOTONIC ns; the GPU's completion's origin)
    int64_t given; // the presentation time given to its swap (0: none)
    int64_t queued; // when its refresh was chosen (queue_picture; 0: not queued): the LATE cause
    bool middle;
    int64_t margin; // the actual scheduling margin, also for interpolated pictures
  };
  // The frame of the picture about to be swapped and its gap, set by play() before the present.
  uint32_t frame = 0, gap = 0;
  uint64_t recv = 0, pub = 0; // that frame's receive and publish
  // One LATE line per late picture (ontime.h) while `late_on` (a profiled run's window: play()),
  // at most kLateCap a run; `origin` is the window's start, `at` the sums at each screen's last
  // new picture, `added` the ring slot of the picture this present added (-1: none), `sched_ok`
  // whether the run-queue waits are read, `threads` how many of the guest's.
  static constexpr uint32_t kLateCap = 2000;
  bool late_on = false, sched_ok = false;
  uint32_t late_lines = 0;
  int threads = 0;
  uint64_t origin = 0;
  LateAcc at[2];
  int added[2] = {-1, -1};
  counter::Rate rate; // the top screen's new pictures a second, for R3's counter
// Per screen: the pictures swapped and not yet resolved, oldest first; the present time of the
// last one resolved (0: none, or the chain was broken); the counts.
  struct Screen {
    Picture ring[kRing];
    int head = 0, count = 0;
    bool on = false; // collection enabled on the current surface and present times supported
    int64_t last = 0;
    int64_t first_visible = 0, last_visible = 0;
    uint64_t visible = 0, midpoints = 0;
    uint64_t pictures[5] = {}; // intervals in refreshes rounded: 1, 2, 3, 4 or more
    uint64_t same = 0; // a picture shown in the refresh of the one before (rounds to 0)
    uint64_t not_shown = 0; // EGL_TIMESTAMP_INVALID_ANDROID: never shown
    uint64_t lost = 0; // no answer (history gone, ring full, surface replaced)
    int64_t off_grid = 0; // the largest distance of an interval from whole refreshes
    // The refresh the last picture was queued for (0: none on this surface); pictures shown at
    // their queued refresh (within half a period), later, earlier.
    int64_t target = 0;
    uint32_t target_frame = 0; // the frame of that picture (Start::pace 1: vblank_spacing)
    uint64_t on_time = 0, later = 0, earlier = 0;
    bool timing = false; // the compositor's timing on this surface
    int64_t latency = 0; // its composite-to-present latency (0: unknown)
    // The display's refresh period, measured: the time between new pictures shown and the
    // refreshes it spans (rounded), summed (WINDOW lines).
    int64_t period_ns = 0;
    uint64_t period_n = 0;
    // The frame of the last picture shown (with `last`), and the new pictures' intervals
    // against their distance in guest VBlanks (ontime.h).
    uint32_t last_frame = 0;
    ontime::Counts vblank;
    // The ids of the last two frames swapped on this surface, older first (backed_up).
    uint64_t recent[2] = {};
    int recents = 0;
    // In a profiled run, each new picture's rendering-complete time, read with its present time
    // (poll(): some refreshes after the swap, so nothing waits for it), less its swap: a histogram
    // in kDoneBin steps, the largest, and how many of the queued pictures completed after the
    // composition they were queued for (their refresh less the composite-to-present latency at
    // their swap: queue_picture).
    bool done_on = false; // the surface reports completion times, in a measured run
    uint32_t done_hist[kDoneBins] = {};
    int64_t done_max = 0;
    uint64_t done_n = 0, done_queued = 0, done_late = 0, done_unknown = 0;
    // In a profiled run: which of kComposeNames the surface supports (a time not supported is
    // never asked); per late_cause result (1-6) the pictures and (1-5) their decisive delays in
    // kDoneBin steps; the new pictures shown composed on the GPU, by the display, or neither
    // known; those composed more than once (last composition start after the first); reads that
    // failed.
    bool comp_on = false;
    bool comp_sup[6] = {};
    uint64_t cause[7] = {};
    uint32_t cause_hist[6][kCauseBins] = {};
    uint64_t gpu_comp = 0, device_comp = 0, comp_unknown = 0, again = 0, comp_failed = 0;
    // In a profiled run: where the queued pictures land (QueuePhase); `given` the presentation
    // time queue_picture gave the picture about to be swapped (0: none).
    bool phase_on = false;
    QueuePhase qp;
    int64_t given = 0;
    int64_t margin = 0;
    int64_t queued_at = 0; // when queue_picture chose the refresh of the picture about to be swapped
    // In a profiled run, from a new picture's swap ([0]) and from its frame's receive by the app
    // ([1]) to its present time, in kDoneBin steps: the latency a queue adds.
    uint32_t latency_hist[2][kDoneBins] = {};
    uint64_t latency_n = 0;
    // The queued pictures shown within half a period of their queued refresh: the sum of their
    // present time less that refresh.
    int64_t off_sum = 0;
    uint64_t off_n = 0;
  } screen[2];
  // In a profiled run, the two panels' phase: each new picture's present time on the bottom less
  // the last one's on the top, modulo the top's measured refresh, in (-half, +half] of it.
  int64_t panel_sum = 0, panel_min = 0, panel_max = 0;
  uint64_t panel_n = 0;
  // Source receipt to the top panel, originals and midpoints counted separately.
  uint32_t pair_hist[2][kDoneBins] = {};
  uint64_t pair_n[2] = {};

  void open(const char* egl_ext) {
    const platform::DisplayTimes times = platform::display_times(egl_ext);
    usable = times.frames;
    late = times.late;
    if (usable && late)
      LOG("display clock: present times come only after later presents: no picture is held back "
          "for one that is pending");
    queue = usable && times.compositor && times.presentation && g_opt.interval == 1;
    LOG("present: new pictures %s",
        !queue ? "shown as soon as they are ready (no EGL_ANDROID_presentation_time, compositor "
                 "timing or swap interval 1)"
        : g_opt.interpolate ? "queued one refresh apart on top with interpolation"
        : picture_spacing(unsigned(g_opt.lever)) == 1
            ? "queued one refresh apart on the display's clock (guest lever divider 1)"
            : "queued two refreshes apart on the display's clock");
  }
  // Before the swap of a picture on screen i, when queueing: the refresh it goes to
  // (picture_refresh), given to the swap as its presentation time. 0 when it is not queued.
  int64_t queue_picture(int i, EGLDisplay display, EGLSurface s) {
    Screen& c = screen[i];
    c.given = 0;
    c.margin = queue_margin(g_opt.native);
    if (!queue || !c.timing) return 0;
    int64_t v[3] = {};
    if (!platform::compositor_timing(display, s, v)) return 0;
    c.latency = v[2];
    int64_t spacing = i == 0 && g_opt.interpolate ? 1 : picture_spacing(unsigned(g_opt.lever));
    if (g_opt.pace == 1 && c.target != 0) spacing = vblank_spacing(spacing, int64_t(frame - c.target_frame));
    c.queued_at = int64_t(now_ns());
    c.margin = picture_margin(g_opt.native, i == 0 && g_opt.interpolate, v[1]);
    const int64_t t = picture_refresh(c.target, c.queued_at, v[0], v[2], v[1], spacing, c.margin);
    if (t == 0 || !platform::present_at(display, s, t - v[1] / 2)) return 0;
    c.target = t, c.given = t - v[1] / 2, c.target_frame = frame;
    return t;
  }
// A new window surface for screen i (under g_present_mu, the render thread): collection on, and
// what the old surface left unresolved is lost (frame ids are the surface's).
  void surface(int i, EGLDisplay display, EGLSurface s) {
    Screen& c = screen[i];
    c.lost += uint64_t(c.count);
    c.count = 0, c.last = 0, c.on = false;
    c.target = 0, c.timing = false; // the next picture goes to the first refresh
    c.recents = 0;
    c.qp.forget(), c.phase_on = false;
    if (!usable) return;
    c.on = platform::frame_times_on(display, s) &&
           platform::frame_time_supported(display, s, kDisplayPresentTime);
    LOG("display clock: the %s screen's present times %s", i == 0 ? "top" : "bottom",
        c.on ? "collected" : "not available");
    c.done_on = c.on && profile_has(core::kProfileOffClock) &&
                platform::frame_time_supported(display, s, kRenderingComplete);
    if (profile_has(core::kProfileOffClock))
      LOG("display clock: the %s screen's GPU completion times %s", i == 0 ? "top" : "bottom",
          c.done_on ? "collected" : "not available");
    c.comp_on = c.on && profile_has(core::kProfileOffClock);
    c.phase_on = c.on && profile_has(core::kProfileOffClock);
    for (int k = 0; k < 6; ++k)
      c.comp_sup[k] = c.comp_on && platform::frame_time_supported(display, s, kComposeNames[k]);
    if (c.comp_on)
      LOG("display clock: the %s screen's compositor times: rendering complete %s, latch %s, "
          "first composition start %s, its GPU finished %s, last composition start %s",
          i == 0 ? "top" : "bottom", c.comp_sup[0] ? "supported" : "not supported",
          c.comp_sup[1] ? "supported" : "not supported",
          c.comp_sup[2] ? "supported" : "not supported",
          c.comp_sup[3] ? "supported" : "not supported",
          c.comp_sup[5] ? "supported" : "not supported");
    if (!queue) return;
    // A surface without the compositor's timing (platform::compositor_timing false) leaves this
    // screen's pictures unqueued.
    int64_t v[3] = {};
    c.timing = platform::compositor_timing(display, s, v) && v[1] > 0;
    c.latency = c.timing ? v[2] : 0;
    LOG("display clock: the %s screen's compositor timing %s: interval %.3f ms, composite to "
        "present %.3f ms", i == 0 ? "top" : "bottom", c.timing ? "used" : "not available",
        double(v[1]) / 1e6, double(v[2]) / 1e6);
  }
  void reset() {
    for (Screen& c : screen) {
      memset(c.pictures, 0, sizeof c.pictures);
      c.same = c.not_shown = c.lost = 0;
      c.first_visible = c.last_visible = 0;
      c.visible = c.midpoints = 0;
      c.off_grid = 0;
      c.on_time = c.later = c.earlier = 0;
      c.vblank = ontime::Counts();
      memset(c.done_hist, 0, sizeof c.done_hist);
      c.done_max = 0;
      c.done_n = c.done_queued = c.done_late = c.done_unknown = 0;
      memset(c.cause, 0, sizeof c.cause);
      memset(c.cause_hist, 0, sizeof c.cause_hist);
      c.gpu_comp = c.device_comp = c.comp_unknown = c.again = c.comp_failed = 0;
      c.qp.clear();
      memset(c.latency_hist, 0, sizeof c.latency_hist);
      c.latency_n = 0, c.off_sum = 0, c.off_n = 0;
    }
    panel_sum = panel_min = panel_max = 0, panel_n = 0;
    memset(pair_hist, 0, sizeof pair_hist);
    pair_n[0] = pair_n[1] = 0;
    late_lines = 0;
    at[0] = at[1] = LateAcc();
    added[0] = added[1] = -1;
  }
  // Before the swap of a new picture on screen i: its frame id, kept until its present time is
  // known.
  void swapping(int i, EGLDisplay display, EGLSurface s, int64_t target, bool middle) {
    Screen& c = screen[i];
    if (!c.on) return;
    uint64_t id = 0;
    if (!platform::next_frame(display, s, &id)) return;
    if (c.count == kRing) { // the oldest never resolved
      c.head = (c.head + 1) % kRing, --c.count, ++c.lost;
      c.last = 0;
      c.qp.broken(); // the next one resolved does not follow the last
    }
    added[i] = (c.head + c.count) % kRing;
    c.ring[added[i]] = Picture{id, target, frame, gap, recv, pub, c.latency, LateAcc(),
                               int64_t(now_ns()), target != 0 ? c.given : 0,
                               target != 0 ? c.queued_at : 0, middle, c.margin};
    ++c.count;
  }
  // Before every swap on screen i, the frame's id, the last two kept (backed_up).
  void queued(int i, EGLDisplay display, EGLSurface s) {
    Screen& c = screen[i];
    uint64_t id = 0;
    if (!c.on || !platform::next_frame(display, s, &id)) return;
    c.recent[0] = c.recent[1], c.recent[1] = id;
    if (c.recents < 2) ++c.recents;
  }
  // Whether screen i's display holds back the pictures: neither of the last two frames swapped
  // has been shown yet (both present times pending). The newer frame is asked first: a frame the
  // compositor replaced by a newer one before showing it can stay pending, so a shown newer frame
  // means the display takes pictures.
  // ASSUMPTION: a surface whose two last frames both still wait for the display has no free
  // buffer, so a present into it would wait; flips if a window surface has more than three
  // buffers (the rule then leaves out a present that would not have waited). False when the
  // present times are not collected, and when they are told late (`late`): the last two swapped
  // then have no time however the display does, and holding them back would keep the presents from
  // coming that bring the times (on the RG DS 2 pictures in the 3 s after a resume).
  bool backed_up(int i, EGLDisplay display, EGLSurface s) {
    const Screen& c = screen[i];
    if (late || !c.on || c.recents < 2) return false;
    const platform::Stamp name = kDisplayPresentTime;
    int64_t newer = 0, older = 0;
    return platform::frame_times(display, s, c.recent[1], 1, &name, &newer) && newer == kPending &&
           platform::frame_times(display, s, c.recent[0], 1, &name, &older) && older == kPending;
  }
// Resolves screen i's pictures whose present time is known, oldest first (under g_present_mu,
// the surface current or not; the platform's frame-time query is safe there).
  void poll(int i, EGLDisplay display, EGLSurface s) {
    Screen& c = screen[i];
    while (c.on && c.count > 0) {
      const Picture& p = c.ring[c.head];
      const platform::Stamp name = kDisplayPresentTime;
      int64_t t = 0;
      if (!platform::frame_times(display, s, p.id, 1, &name, &t)) {
        ++c.lost, c.last = 0;
        c.qp.broken();
      } else if (t == kPending) {
        return;
      } else if (t == kInvalid) {
        ++c.not_shown;
        done(c, display, s, p);
        c.qp.broken();
      } else {
        done(c, display, s, p);
        compose(c, display, s, p);
        if (t > c.last_visible) {
          if (!c.first_visible) c.first_visible = t;
          c.last_visible = t;
          ++c.visible;
          if (p.middle) ++c.midpoints;
          if (i == 0) rate.picture(t);
        }
        if (c.last != 0) {
          const int64_t r = (t - c.last + kRefresh / 2) / kRefresh;
          if (r < 1) ++c.same;
          else ++c.pictures[r > 4 ? 4 : r];
          if (r >= 1) c.period_ns += t - c.last, c.period_n += uint64_t(r);
          const int64_t off = t - c.last - r * kRefresh;
          if ((off < 0 ? -off : off) > c.off_grid) c.off_grid = off < 0 ? -off : off;
          const int64_t rr = r < 0 ? 0 : r, vb = int64_t(p.frame - c.last_frame);
          c.vblank.add(rr, vb, int64_t(p.gap));
          if (ontime::classify(rr, vb, int64_t(p.gap)) == ontime::kLate)
            late_line(i, p, t, c.last + vb * kRefresh, rr - vb);
        }
        c.last = t, c.last_frame = p.frame;
        if (profile_has(core::kProfileOffClock)) timed(i, p, t);
        if (p.target != 0) {
          if (t < p.target - kRefresh / 2) ++c.earlier;
          else if (t > p.target + kRefresh / 2) ++c.later;
          else ++c.on_time;
        }
        // Where it landed against its queued refresh (QueuePhase).
        if (c.phase_on && p.target != 0) {
          c.qp.add(p.target, p.given, t, kRefresh);
        } else if (c.phase_on) {
          c.qp.broken(), c.qp.presented(t);
        }
      }
      c.head = (c.head + 1) % kRing, --c.count;
    }
  }
  // Picture p of screen i was shown at t: its latency, its distance from the queued refresh, and
  // on the bottom the panels' phase.
  void timed(int i, const Picture& p, int64_t t) {
    Screen& c = screen[i];
    const int64_t from[2] = {p.swap, int64_t(p.recv)};
    for (int k = 0; k < 2; ++k) {
      const int64_t b = t < from[k] ? 0 : (t - from[k]) / kDoneBin;
      const int bin = b >= kDoneBins ? kDoneBins - 1 : int(b);
      ++c.latency_hist[k][bin];
      if (i == 0 && k == 1 && g_opt.interpolate) {
        ++pair_hist[p.middle][bin];
        ++pair_n[p.middle];
      }
    }
    ++c.latency_n;
    if (p.target != 0 && t - p.target <= kRefresh / 2 && p.target - t <= kRefresh / 2)
      c.off_sum += t - p.target, ++c.off_n;
    const Screen& top = screen[0];
    if (i != 1 || top.last == 0) return;
    const int64_t period =
        top.period_n == 0 ? kRefresh : top.period_ns / int64_t(top.period_n);
    int64_t d = (t - top.last) % period;
    if (d > period / 2) d -= period;
    else if (d <= -(period / 2)) d += period;
    if (panel_n == 0 || d < panel_min) panel_min = d;
    if (panel_n == 0 || d > panel_max) panel_max = d;
    panel_sum += d, ++panel_n;
  }
  // The upper edge of the step that holds the share q of the n values of a kDoneBin histogram (ms).
  static double step_at(const uint32_t* hist, uint64_t n, double q) {
    const uint64_t want = uint64_t(q * double(n) + 0.999999);
    uint64_t sum = 0;
    for (int b = 0; b < kDoneBins; ++b) {
      sum += hist[b];
      if (sum >= want && sum > 0) return double((b + 1) * kDoneBin) / 1e6;
    }
    return 0;
  }
  // Picture p's GPU completion, once its present time is known (poll()).
  void done(Screen& c, EGLDisplay display, EGLSurface s, const Picture& p) {
    if (!c.done_on) return;
    const platform::Stamp name = kRenderingComplete;
    int64_t t = 0;
    if (!platform::frame_times(display, s, p.id, 1, &name, &t) || t < 0) {
      ++c.done_unknown;
      return;
    }
    const int64_t d = t - p.swap;
    const int64_t b = d < 0 ? 0 : d / kDoneBin;
    ++c.done_hist[b >= kDoneBins ? kDoneBins - 1 : b];
    if (c.done_n == 0 || d > c.done_max) c.done_max = d;
    ++c.done_n;
    if (p.target != 0) {
      ++c.done_queued;
      if (t > p.target - p.latency) ++c.done_late;
    }
  }
  // Picture p's compositor times, once its present time is known (poll(); the latch and
  // composition come before the present): GPU or display composition, and a picture shown later
  // than queued sorted by late_cause.
  void compose(Screen& c, EGLDisplay display, EGLSurface s, const Picture& p) {
    if (!c.comp_on) return;
    platform::Stamp names[6];
    int at[6], n = 0;
    for (int k = 0; k < 6; ++k)
      if (c.comp_sup[k]) at[k] = n, names[n++] = kComposeNames[k];
      else at[k] = -1;
    int64_t got[6] = {};
    if (n > 0 && !platform::frame_times(display, s, p.id, n, names, got)) {
      ++c.comp_failed;
      return;
    }
    int64_t v[6];
    for (int k = 0; k < 6; ++k) v[k] = at[k] < 0 ? kUnsupported : got[at[k]];
    if (v[3] == 0 || v[3] == kInvalid) ++c.device_comp;
    else if (v[3] > 0) ++c.gpu_comp;
    else ++c.comp_unknown;
    if (v[2] > 0 && v[5] > v[2]) ++c.again;
    int64_t delay = 0;
    const int r = late_cause(p.target, p.latency, kRefresh, v, &delay);
    if (r == 0) return;
    ++c.cause[r];
    if (r <= 5) {
      const int64_t b = delay < 0 ? 0 : delay / kDoneBin;
      ++c.cause_hist[r][b >= kCauseBins ? kCauseBins - 1 : b];
    }
  }
// The upper edge of the step that holds the share q of a late_cause delay histogram (ms).
  static double cause_at(const uint32_t* hist, uint64_t n, double q) {
    const uint64_t want = uint64_t(q * double(n) + 0.999999);
    uint64_t sum = 0;
    for (int b = 0; b < kCauseBins; ++b) {
      sum += hist[b];
      if (sum >= want && sum > 0) return double((b + 1) * kDoneBin) / 1e6;
    }
    return 0;
  }
// The upper edge of the step that holds the share q of the completions (ms).
  static double done_at(const Screen& c, double q) {
    const uint64_t want = uint64_t(q * double(c.done_n) + 0.999999);
    uint64_t sum = 0;
    for (int b = 0; b < kDoneBins; ++b) {
      sum += c.done_hist[b];
      if (sum >= want && sum > 0) return double((b + 1) * kDoneBin) / 1e6;
    }
    return 0;
  }
  // After a present that showed a new picture on screen i, its interval: the sums now less the
  // sums at the screen's last new picture.
  void fill(int i, const LateAcc& now) {
    if (added[i] >= 0) screen[i].ring[added[i]].d = now.minus(at[i]);
    at[i] = now, added[i] = -1;
  }
  // The LATE line of a late picture p of screen i, shown at
// `shown`, due at `due` (the picture before it on the display plus the guest VBlanks between
// their frames, in refreshes: when it would have been on time), `by` refreshes late. Times
// relative to the app's receive of its frame; the interval from the screen's new picture before.
  void late_line(int i, const Picture& p, int64_t shown, int64_t due, int64_t by) {
    if (!late_on) return;
    if (late_lines >= kLateCap) {
      if (late_lines++ == kLateCap)
        LOG("LATE: %u lines printed, the cap: later late pictures are counted, not printed",
            kLateCap);
      return;
    }
    ++late_lines;
    const auto rel = [&](int64_t t) { return double(t - int64_t(p.recv)) / 1e6; };
    const auto ms = [](uint64_t v) { return double(v) / 1e6; };
    const LateAcc& d = p.d;
    // When its refresh was chosen, which one, and why it missed the one it was due at
    // (ontime::why_late).
    const int64_t margin = p.margin;
    const ontime::Why why = ontime::why_late(int64_t(p.pub), int64_t(p.recv), p.queued, p.target,
                                             due, p.latency, margin, kRefresh);
    const double target_r =
        p.target != 0 ? double(p.target - due) / double(kRefresh) : 0.0;
    LOG("LATE %s frame %u at %.3f s: %lld refreshes late; ms from the app's receive: publish %.3f, "
        "due %.3f, composite-to-present %.3f, shown %.3f; in the interval: parse %.3f draw %.3f "
        "replay rest %.3f present %.3f swap %.3f buffer wait %.3f ms; count-path queries %llu wait "
        "%.3f ms; runnable-waiting render %.3f guest main %.3f guest all %.3f ms (%d threads); "
        "queued %.3f ms, margin %.3f ms, queued for due %+.2f refreshes; cause %s",
        i == 0 ? "top" : "bottom", p.frame, double(shown - int64_t(origin)) / 1e9, (long long)by,
        rel(int64_t(p.pub)), rel(due), double(p.latency) / 1e6, rel(shown), ms(d.parse),
        ms(d.draw), ms(d.rest), ms(d.present), ms(d.swap), ms(d.buffer),
        (unsigned long long)d.queries, ms(d.query_ns), sched_ok ? ms(d.render) : -1.0,
        sched_ok ? ms(d.main) : -1.0, sched_ok ? ms(d.all) : -1.0, threads,
        p.queued != 0 ? rel(p.queued) : 0.0, double(margin) / 1e6, target_r,
        ontime::why_name(why));
  }
  void log() const {
    if (!usable) {
      LOG("MEASURE pictures on the display: no present times (EGL_ANDROID_get_frame_timestamps "
          "missing)");
      return;
    }
    for (int i = 0; i < 2; ++i) {
      const Screen& c = screen[i];
      const uint64_t* q = c.pictures;
      if (i == 0 && g_opt.interpolate && c.last_visible > c.first_visible)
        LOG("MEASURE top interpolation: %llu distinct display times, %llu midpoints, %.2f fps",
            (unsigned long long)c.visible, (unsigned long long)c.midpoints,
            double(c.visible - 1) * 1e9 / double(c.last_visible - c.first_visible));
      LOG("MEASURE pictures on the display, %s: %llu intervals between new pictures shown; in "
          "refreshes: 1: %llu, 2: %llu, 3: %llu, 4+: %llu; in the same refresh %llu, never shown "
          "%llu, present time lost %llu; the largest distance of an interval from whole refreshes "
          "%.2f ms; queued: at their refresh %llu, later %llu, earlier %llu; against the guest's "
          "VBlanks: on time %llu, late %llu (by 2 or more refreshes %llu), early %llu, load "
          "pauses %llu (left out); on time %.2f %%",
          i == 0 ? "top" : "bottom", (unsigned long long)(q[1] + q[2] + q[3] + q[4]),
          (unsigned long long)q[1], (unsigned long long)q[2], (unsigned long long)q[3],
          (unsigned long long)q[4], (unsigned long long)c.same, (unsigned long long)c.not_shown,
          (unsigned long long)c.lost, double(c.off_grid) / 1e6, (unsigned long long)c.on_time,
          (unsigned long long)c.later, (unsigned long long)c.earlier,
          (unsigned long long)c.vblank.on_time, (unsigned long long)c.vblank.late,
          (unsigned long long)c.vblank.late2, (unsigned long long)c.vblank.early,
          (unsigned long long)c.vblank.pauses, c.vblank.share());
    }
    if (g_opt.profile == 0) return;
    for (int i = 0; i < 2; ++i) {
      const Screen& c = screen[i];
      if (!c.done_on) {
        LOG("MEASURE gpu done, %s: no completion times (EGL_RENDERING_COMPLETE_TIME_ANDROID not "
            "supported)", i == 0 ? "top" : "bottom");
        continue;
      }
      LOG("MEASURE gpu done, %s: %llu new pictures; ms from the swap to the GPU's completion: p50 "
          "%.1f p95 %.1f max %.3f; completed after the composition queued for %llu of %llu "
          "queued; completion not known %llu",
          i == 0 ? "top" : "bottom", (unsigned long long)c.done_n, done_at(c, 0.50),
          done_at(c, 0.95), double(c.done_max) / 1e6, (unsigned long long)c.done_late,
          (unsigned long long)c.done_queued, (unsigned long long)c.done_unknown);
    }
    // MEASURE compositor, per screen.
    static const char* const kTimeNames[6] = {"rendering complete", "latch",
                                              "first composition start", "its GPU finished",
                                              "display present", "last composition start"};
    static const char* const kCauseNames[6] = {
        "", "(a) rendering complete after the queued composition", "(b) latched late",
        "(c) composition GPU finished after the refresh", "(d) composed in time, shown later",
        "(e) none of these"};
    for (int i = 0; i < 2; ++i) {
      const Screen& c = screen[i];
      if (!c.comp_on) {
        LOG("MEASURE compositor, %s: no compositor times (present times not collected)",
            i == 0 ? "top" : "bottom");
        continue;
      }
      char missing[160] = "";
      for (int k = 0; k < 6; ++k)
        if (!c.comp_sup[k])
          snprintf(missing + strlen(missing), sizeof missing - strlen(missing), "%s%s",
                   missing[0] ? ", " : "", kTimeNames[k]);
      char causes[640] = "";
      uint64_t later = 0;
      for (int r = 1; r <= 6; ++r) later += c.cause[r];
      for (int r = 1; r <= 5; ++r)
        snprintf(causes + strlen(causes), sizeof causes - strlen(causes),
                 "%s %llu (ms p50 %.1f p95 %.1f); ", kCauseNames[r],
                 (unsigned long long)c.cause[r], cause_at(c.cause_hist[r], c.cause[r], 0.50),
                 cause_at(c.cause_hist[r], c.cause[r], 0.95));
      LOG("MEASURE compositor, %s: %llu new pictures shown: composed on the GPU %llu, by the "
          "display %llu, not known %llu, composed more than once %llu, times not read %llu; "
          "later than queued %llu: %sundecided (a time not known) %llu; times not supported: %s",
          i == 0 ? "top" : "bottom",
          (unsigned long long)(c.gpu_comp + c.device_comp + c.comp_unknown),
          (unsigned long long)c.gpu_comp, (unsigned long long)c.device_comp,
          (unsigned long long)c.comp_unknown, (unsigned long long)c.again,
          (unsigned long long)c.comp_failed, (unsigned long long)later, causes,
          (unsigned long long)c.cause[6], missing[0] ? missing : "none");
    }
    // MEASURE latency, per screen, and the panels' phase (timed()).
    for (int i = 0; i < 2; ++i) {
      const Screen& c = screen[i];
      LOG("MEASURE latency, %s: %llu new pictures; ms to the panel from the swap: p50 %.1f p95 "
          "%.1f, from the frame's receive: p50 %.1f p95 %.1f; present - queued refresh of the "
          "pictures shown at it: mean %+.3f ms of %llu",
          i == 0 ? "top" : "bottom", (unsigned long long)c.latency_n,
          step_at(c.latency_hist[0], c.latency_n, 0.50),
          step_at(c.latency_hist[0], c.latency_n, 0.95),
          step_at(c.latency_hist[1], c.latency_n, 0.50),
          step_at(c.latency_hist[1], c.latency_n, 0.95),
          c.off_n == 0 ? 0.0 : double(c.off_sum) / double(c.off_n) / 1e6,
          (unsigned long long)c.off_n);
    }
    if (g_opt.interpolate) {
      for (int j = 0; j < 2; ++j)
        LOG("MEASURE top %s: %llu timed, ms from receive p50 %.1f p95 %.1f",
            j ? "midpoints" : "originals", (unsigned long long)pair_n[j],
            step_at(pair_hist[j], pair_n[j], 0.50), step_at(pair_hist[j], pair_n[j], 0.95));
    }
    LOG("MEASURE panels: the bottom screen's presents are %+.3f ms after the top's, modulo the "
        "refresh (mean of %llu; from %+.3f to %+.3f ms)",
        panel_n == 0 ? 0.0 : double(panel_sum) / double(panel_n) / 1e6,
        (unsigned long long)panel_n, double(panel_min) / 1e6, double(panel_max) / 1e6);
    // MEASURE phase, per screen (QueuePhase).
    for (int i = 0; i < 2; ++i) {
      const Screen& c = screen[i];
      const QueuePhase& q = c.qp;
      if (!c.phase_on) {
        LOG("MEASURE phase, %s: not measured (present times not collected)",
            i == 0 ? "top" : "bottom");
        continue;
      }
      uint64_t n = q.below + q.above;
      char offsets[1200] = "";
      for (int k = 0; k < QueuePhase::kOffsetMax - QueuePhase::kOffsetMin; ++k) {
        if (q.offset[k] == 0) continue;
        n += q.offset[k];
        snprintf(offsets + strlen(offsets), sizeof offsets - strlen(offsets), "%s%+.1f: %llu",
                 offsets[0] ? ", " : "", double(k + QueuePhase::kOffsetMin) / 10.0,
                 (unsigned long long)q.offset[k]);
      }
      char phases[300] = "";
      for (int k = 0; k < 10; ++k)
        snprintf(phases + strlen(phases), sizeof phases - strlen(phases), "%s0.%d: %llu",
                 k ? ", " : "", k, (unsigned long long)q.phase[k]);
      LOG("MEASURE phase, %s: %llu queued pictures shown; present - queued refresh in tenths of a "
          "period [k/10, (k+1)/10): %s (below -3.0: %llu, from +4.0: %llu); presentation time "
          "given - the last present at or before it, in tenths of a period: %s, undecided %llu; "
          "earlier than queued: after a late picture %llu, after one not late %llu, undecided "
          "%llu; pairs: late then early %llu, early then late %llu",
          i == 0 ? "top" : "bottom", (unsigned long long)n, offsets[0] ? offsets : "none",
          (unsigned long long)q.below, (unsigned long long)q.above, phases,
          (unsigned long long)q.phase_undecided, (unsigned long long)q.early_after_late,
          (unsigned long long)q.early_after_not_late, (unsigned long long)q.early_undecided,
          (unsigned long long)q.late_then_early, (unsigned long long)q.early_then_late);
    }
  }
};

// ASSUMPTION: the 3DS screens are 240 pixels along one axis (top 400x240, bottom 320x240), so
// the framebuffer's `width` rows give a 240 x width texel texture at 1x; flips if the game's
// framebuffer dimensions differ.
// Shows screen i (its framebuffer's `width` rows as the GL texture `image`, tex_w x tex_h texels:
// 240 x width at 1x, the panel's size with --ei native 1) turned as an image of tex_h x tex_w
// pixels on its surface, and swaps. Under g_present_mu. `clock` collects the display's present
// times; `picture`: the present shows a new picture in the measure window, whose present time is
// counted. `buffer_ns` gets the make-current and the first clear time. `count`: the present's
// parts are added to it (PresentCount), nullptr outside a measured run.
// --shot (core::Start::shot): the panel's picture as it was just drawn, the whole surface, into
// <files>/shot-top.ppm or shot-bottom.ppm (binary PPM, top row first). The read waits for the GPU,
// so the run's times after it are not a measurement's.
// With --shot the in-game menu's pictures are written too, each time the menu is drawn, as
// shot-menu-top.ppm and shot-menu-bottom.ppm (g_shot_menu, set by menu_hold): what a device
// check of the menu looks at.
bool g_shot_due[2] = {false, false};
bool g_shot_menu = false;
void write_shot(int index, int width, int height) {
  const size_t row = size_t(width) * 4;
  uint8_t* px = static_cast<uint8_t*>(malloc(row * size_t(height)));
  if (px == nullptr) return;
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px);
  char path[1200];
  snprintf(path, sizeof path, "%s/shot-%s%s.ppm", g_opt.files, g_shot_menu ? "menu-" : "",
           index == 0 ? "top" : "bottom");
  FILE* f = fopen(path, "wb");
  if (f != nullptr) {
    fprintf(f, "P6\n%d %d\n255\n", width, height);
    for (int y = height - 1; y >= 0; --y) // GL's rows count from the bottom
      for (int x = 0; x < width; ++x) fwrite(px + size_t(y) * row + size_t(x) * 4, 1, 3, f);
    fclose(f);
  }
  LOG("shot: %s %s, %dx%d", path, f != nullptr ? "written" : "not written", width, height);
  free(px);
}

// The in-game menu's picture over a screen (menu.h), and a toast's over the top one: a canvas of
// half the surface's size per screen, painted on the CPU, uploaded as an RGBA texture and drawn
// over the screen's image with its alpha, each canvas pixel on 2x2 surface pixels (nearest). All
// on the render thread; the GL objects belong to the context they were made in (a savestate's
// load restart keeps the same context).
struct Overlay {
  EGLContext in = EGL_NO_CONTEXT;
  GLuint program = 0, tex[2] = {0, 0};
  uint32_t* px[2] = {nullptr, nullptr};
  int w[2] = {0, 0}, h[2] = {0, 0};
  bool menu = false; // the menu's canvases are uploaded and shown on both screens
  uint32_t toast_seq = 0; // the g_toast_seq the top's texture holds (when it holds a toast)
  bool top_is_toast = false;
};
Overlay g_overlay;
constexpr const char* kOverlayFragment =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D image;\n"
    "in vec2 uv;\n"
    "out vec4 colour;\n"
    "void main() { colour = texture(image, uv); }\n";

// Screen `index`'s canvas for a surface of w x h, cleared of nothing: the painter fills it.
menu::Canvas overlay_canvas(int index, int w, int h) {
  Overlay& o = g_overlay;
  const int cw = w / 2 > 0 ? w / 2 : 1, ch = h / 2 > 0 ? h / 2 : 1;
  if (o.px[index] == nullptr || o.w[index] != cw || o.h[index] != ch) {
    free(o.px[index]);
    o.px[index] = static_cast<uint32_t*>(calloc(size_t(cw) * size_t(ch), 4));
    o.w[index] = cw, o.h[index] = ch;
  }
  return {o.px[index], o.px[index] != nullptr ? cw : 0, o.px[index] != nullptr ? ch : 0};
}

// The canvas of screen `index` into its texture, in `context` (current on this thread). The
// replay's unpack state is put back: it uploads the game's textures with its own.
void overlay_upload(int index, EGLContext context) {
  Overlay& o = g_overlay;
  if (o.px[index] == nullptr) return;
  if (o.in != context) { // another run's context: nothing of the last one is there
    o.in = context;
    o.program = glCreateProgram();
    glAttachShader(o.program, compile(GL_VERTEX_SHADER, blit::kVertex));
    glAttachShader(o.program, compile(GL_FRAGMENT_SHADER, kOverlayFragment));
    glLinkProgram(o.program);
    glUseProgram(o.program);
    glUniform1i(glGetUniformLocation(o.program, "image"), 0);
    glGenTextures(2, o.tex);
    for (int i = 0; i < 2; ++i) {
      glBindTexture(GL_TEXTURE_2D, o.tex[i]);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
  }
  GLint buffer = 0, align = 4, row = 0, skip_rows = 0, skip_px = 0;
  glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row);
  glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows);
  glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_px);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, o.tex[index]);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, o.w[index], o.h[index], 0, GL_RGBA, GL_UNSIGNED_BYTE,
               o.px[index]);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(buffer));
  glPixelStorei(GL_UNPACK_ALIGNMENT, align);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, row);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, skip_rows);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, skip_px);
}

// In present(), after the screen's image: the menu's picture, or on the top screen a toast while
// it is due. The blend function is the replay's to keep, so it is put back; blending is off at
// every present's start (present()).
void overlay_draw(int index, int width, int height, EGLContext context, GLuint vao) {
  Overlay& o = g_overlay;
  bool show = o.menu;
  if (!show && index == 0 && g_toast_until != 0) {
    if (now_ns() >= g_toast_until) {
      g_toast_until = 0;
    } else {
      if (!o.top_is_toast || o.toast_seq != g_toast_seq || o.in != context) {
        const menu::Canvas c = overlay_canvas(0, width, height);
        if (c.w == 0) return;
        menu::paint_toast(g_toast, c);
        overlay_upload(0, context);
        o.top_is_toast = true, o.toast_seq = g_toast_seq;
      }
      show = true;
    }
  }
  if (!show || o.in != context || o.tex[index] == 0) return;
  GLint src_rgb = GL_ONE, dst_rgb = GL_ZERO, src_a = GL_ONE, dst_a = GL_ZERO;
  glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_a);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_a);
  GLint eq_rgb = GL_FUNC_ADD, eq_a = GL_FUNC_ADD;
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq_rgb);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eq_a);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glViewport(0, 0, width, height);
  glBindSampler(0, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, o.tex[index]);
  glUseProgram(o.program);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_BLEND);
  glBlendEquationSeparate(GLenum(eq_rgb), GLenum(eq_a));
  glBlendFuncSeparate(GLenum(src_rgb), GLenum(dst_rgb), GLenum(src_a), GLenum(dst_a));
}

// The menu's screenshot: with g_grab[index] set, present() keeps the surface's pixels as it
// drew them (RGBA, GL's rows: the bottom one first) before any overlay.
struct Grab {
  bool due = false;
  uint8_t* px = nullptr;
  int w = 0, h = 0;
};
Grab g_grab[2];
void grab_surface(int index, int width, int height) {
  Grab& g = g_grab[index];
  g.due = false;
  free(g.px);
  g.px = static_cast<uint8_t*>(malloc(size_t(width) * size_t(height) * 4));
  g.w = width, g.h = height;
  if (g.px == nullptr) return;
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, g.px);
}

bool present(EGLDisplay display, EGLContext context, Screen& s, GLuint image, uint32_t width,
             uint32_t tex_w, uint32_t tex_h, GLuint program, GLuint vao, int index,
             uint64_t* swap_ns, DisplayClock& clock, bool picture, uint64_t* buffer_ns,
             PresentCount::Screen* count, bool middle = false) {
  const EGLSurface surface = g_surface[index];
  uint64_t b0 = now_ns();
  const uint64_t w0 = b0, c0 = count != nullptr ? cpu_ns() : 0;
  if (!eglMakeCurrent(display, surface, surface, context)) return false;
  uint64_t buffer = now_ns() - b0;
  const uint64_t c1 = count != nullptr ? cpu_ns() : 0; // the make-current's CPU ends here
  if (s.made != g_surfaces_made) s.placed = false, s.made = g_surfaces_made;
  if (!s.placed) clock.surface(index, display, surface); // a new surface
  // A timestamp query waits for vkgl's presenter. Poll once per pair, before the midpoint.
  if (!s.after_middle) clock.poll(index, display, surface);
  s.after_middle = middle;
// Invariant: the placement fits the image shown. The screen's texture size is the game's
// transfer's (targets.h screen_texture): a screen's first image can come at another size than
// the later ones (a cropped transfer at --ei native 2: 240 instead of 480 texels across), and a
// placement made for it would squeeze every later image.
// ASSUMPTION: a 2x screen is 480 texels across, twice the 3DS screen's 240, and a cropped
// transfer can come at 240 texels across; flips if the game's transfer sizes differ.
  if (s.placed && (s.tex_w != tex_w || s.tex_h != tex_h)) s.placed = false;
  if (!s.placed) {
    eglQuerySurface(display, surface, EGL_WIDTH, &s.width);
    eglQuerySurface(display, surface, EGL_HEIGHT, &s.height);
// the largest size that fits keeping its shape, centred (blit.h, place); an image
// at the panel's own size (--ei native 1) at scale 1 in the same place. With the guest's panel
// lever the top fills its surface (blit.h fill).
    const blit::Place p = index == 0 && top_fills_panel(unsigned(g_opt.lever))
                              ? blit::fill(s.width, s.height)
                              : blit::place(s.width, s.height, int(tex_h), int(tex_w));
    s.x = p.x, s.y = p.y, s.w = p.w, s.h = p.h;
    s.placed = true, s.tex_w = tex_w, s.tex_h = tex_h;
    eglSwapInterval(display, g_opt.interval);
// Surface y counts from the bottom; the log gives the top-left corner as screencap sees it.
    LOG("present %s screen on display %d surface %dx%d image %ux%u at x=%d y=%d size %dx%d",
        index == 0 ? "top" : "bottom", g_opt.display[index],
        s.width, s.height, tex_h, tex_w, s.x, s.height - s.y - s.h, s.w, s.h);
    if (index == 1) input_place(s.x, s.height - s.y - s.h, s.w, s.h, int(width));
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glViewport(0, 0, s.width, s.height);
  glClearColor(0, 0, 0, 1);
  const uint64_t c2 = count != nullptr ? cpu_ns() : 0;
  b0 = now_ns();
  glClear(GL_COLOR_BUFFER_BIT);
  const uint64_t blit_w = now_ns(), blit_c = count != nullptr ? cpu_ns() : 0;
  buffer += blit_w - b0;
  *buffer_ns += buffer;
  if (middle) {
    glBindVertexArray(vao);
    s.history.draw(image, 0, s.x, s.y, s.w, s.h);
  } else {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, image);
    const int filter = blit::filter({s.x, s.y, s.w, s.h}, int(tex_h), int(tex_w), g_opt.native == 2,
                                    g_opt.smooth != 0);
  // blit.h's `reduce` 2 reads through a linear sampler, made once in each context.
    static GLuint linear = 0;
    static EGLContext linear_in = EGL_NO_CONTEXT; // a later run's context has no such sampler
    if (filter == 2 && (linear == 0 || linear_in != context)) {
      linear_in = context;
      glGenSamplers(1, &linear);
      glSamplerParameteri(linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glSamplerParameteri(linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glSamplerParameteri(linear, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glSamplerParameteri(linear, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
  // blit.h's `reduce` 0 reads through a nearest sampler, whatever the image's own filter is.
    static GLuint nearest = 0;
    static EGLContext nearest_in = EGL_NO_CONTEXT;
    if (filter == 0 && (nearest == 0 || nearest_in != context)) {
      nearest_in = context;
      glGenSamplers(1, &nearest);
      glSamplerParameteri(nearest, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glSamplerParameteri(nearest, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glSamplerParameteri(nearest, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glSamplerParameteri(nearest, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindSampler(0, filter == 2 ? linear : filter == 0 ? nearest : 0);
    glViewport(s.x, s.y, s.w, s.h);
    glUseProgram(program);
    glUniform2i(glGetUniformLocation(program, "size"), GLint(tex_w), GLint(tex_h));
  // ASSUMPTION: the 3DS top screen's 400x240 at 2x is 800x480 and its place on the target's
  // 640x480 panel is 640x384 (5:3); flips if the panel size or the screen's native size differs.
  // --ei native 2 : the top's 800x480 on its 640x384 place, box-filtered (blit.h).
    glUniform2i(glGetUniformLocation(program, "place"), s.w, s.h);
  // Only with --ei native 2: at 1x and native 1 an image larger than a small surface keeps the
  // nearest pick it always had.
    glUniform1i(glGetUniformLocation(program, "reduce"), filter);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
// R3's counter, the top screen's new pictures in the last whole
// second of the display's clock (counter.h), as digits in the bar above the image; nothing
// before the first second is complete. A present time comes a few refreshes after its swap:
// seconds are closed 200 ms behind now, so that a second's last pictures are in it.
  if (index == 0 && g_counter.load(std::memory_order_relaxed)) {
    // Times told late come up to four presents after their swap (DisplayClock::late).
    clock.rate.advance(int64_t(now_ns()) - (clock.late ? 500000000 : 200000000));
    if (clock.rate.last >= 0) {
      int r[21][4];
      const int n = counter::rects(uint32_t(clock.rate.last), 12, 11, s.height, r);
      g_counter_drawn.store(clock.rate.last, std::memory_order_relaxed);
      glEnable(GL_SCISSOR_TEST);
      glClearColor(1.0f, 0.85f, 0.2f, 1.0f);
      for (int k = 0; k < n; ++k) {
        glScissor(r[k][0], r[k][1], r[k][2], r[k][3]);
        glClear(GL_COLOR_BUFFER_BIT);
      }
      glDisable(GL_SCISSOR_TEST);
    }
  }
  if (!middle && g_grab[index].due) grab_surface(index, s.width, s.height);
  overlay_draw(index, s.width, s.height, context, vao);
  if (!middle && g_shot_due[index]) g_shot_due[index] = false, write_shot(index, s.width, s.height);
  if (g_opt.profile == 2) glFinish();
  const uint64_t blit_end_w = now_ns(), blit_end_c = count != nullptr ? cpu_ns() : 0;
  const int64_t target = clock.queue_picture(index, display, surface);
  if (picture) clock.swapping(index, display, surface, target, middle);
  clock.queued(index, display, surface);
  const uint64_t t = now_ns(), tc = count != nullptr ? cpu_ns() : 0;
  bool ok;
  {
    ledger::Scope part(&ledger::render(), ledger::kSwap);
#ifdef MSR_VULKAN
    vkgl::pair_swaps(middle);
#endif
    ok = platform::swap(index, display, surface); // eglSwapBuffers, and KMS's flip on Linux
#ifdef MSR_VULKAN
    vkgl::pair_swaps(false);
#endif
  }
  const uint64_t t1 = now_ns();
  *swap_ns += t1 - t;
  if (count != nullptr) {
    const uint64_t t1c = cpu_ns();
    ++count->presents;
    const uint64_t w[PresentCount::kParts - 1] = {buffer, blit_end_w - blit_w, t1 - t};
    const uint64_t c[PresentCount::kParts - 1] = {(c1 - c0) + (blit_c - c2), blit_end_c - blit_c,
                                                  t1c - tc};
    uint64_t ws = 0, cs = 0;
    for (int p = 0; p < PresentCount::kParts - 1; ++p)
      count->wall[p] += w[p], count->cpu[p] += c[p], ws += w[p], cs += c[p];
    const uint64_t wall = t1 - w0, cpu = t1c - c0;
    count->wall[PresentCount::kOther] += wall > ws ? wall - ws : 0;
    count->cpu[PresentCount::kOther] += cpu > cs ? cpu - cs : 0;
  }
  return ok;
}

int compare_u64(const void* a, const void* b) {
  const uint64_t x = *static_cast<const uint64_t*>(a), y = *static_cast<const uint64_t*>(b);
  return x < y ? -1 : x > y;
}

// The GPU's time for each replayed frame: with profile 1 or 2 and GL_EXT_disjoint_timer_query, a
// TIME_ELAPSED query around session_frame() measures the GPU time of the work that frame's replay
// queued (its draws, loads, transfers, read-backs), read a few frames later so that nothing waits
// for it. Results from a frame during which the GPU reported a disjoint operation are dropped and
// counted. The query runs on every frame from the first measured one; frames before are not
// queried. Entry points come from eglGetProcAddress (the extension's own, *EXT).
// ASSUMPTION: the extension's tokens and queries (TIME_ELAPSED_EXT 0x88BF, GPU_DISJOINT_EXT
// 0x8FBB, QUERY_RESULT(_AVAILABLE)_EXT 0x8866/0x8867) behave as their names say; flips if a
// device reports a different token or result. On a tiling GPU the time may leave out writing
// tiles to memory.
struct GpuTimer {
  static constexpr GLenum kTimeElapsed = 0x88BF, kDisjoint = 0x8FBB; // the extension's tokens
  static constexpr int kRing = 8;
  void (*gen)(GLsizei, GLuint*) = nullptr;
  void (*begin)(GLenum, GLuint) = nullptr;
  void (*end)(GLenum) = nullptr;
  void (*get_uiv)(GLuint, GLenum, GLuint*) = nullptr;
  void (*get_u64v)(GLuint, GLenum, uint64_t*) = nullptr;
  GLuint id[kRing] = {};
  bool pending[kRing] = {};
  int next = 0;
  bool usable = false, running = false;
  uint64_t sum_ns = 0;
  uint32_t frames = 0, disjoint = 0, skipped = 0;

  void open(bool wanted, bool has_extension) {
    if (!wanted || !has_extension) return;
    gen = reinterpret_cast<void (*)(GLsizei, GLuint*)>(eglGetProcAddress("glGenQueriesEXT"));
    begin = reinterpret_cast<void (*)(GLenum, GLuint)>(eglGetProcAddress("glBeginQueryEXT"));
    end = reinterpret_cast<void (*)(GLenum)>(eglGetProcAddress("glEndQueryEXT"));
    get_uiv = reinterpret_cast<void (*)(GLuint, GLenum, GLuint*)>(
        eglGetProcAddress("glGetQueryObjectuivEXT"));
    get_u64v = reinterpret_cast<void (*)(GLuint, GLenum, uint64_t*)>(
        eglGetProcAddress("glGetQueryObjectui64vEXT"));
    usable = gen != nullptr && begin != nullptr && end != nullptr && get_uiv != nullptr &&
             get_u64v != nullptr;
    if (usable) {
      while (glGetError() != GL_NO_ERROR) {
      }
      gen(kRing, id);
      GLint d = 0;
      glGetIntegerv(kDisjoint, &d); // clears the flag
      usable = glGetError() == GL_NO_ERROR;
    }
    LOG("GPU timer: %s", usable ? "TIME_ELAPSED queries per replayed frame" : "not usable");
  }
  void reset() { sum_ns = 0, frames = disjoint = skipped = 0; }
// Reads the results that are ready (all of them when `wait`).
  void poll(bool wait) {
    for (int n = 0; n < kRing; ++n) {
      const int i = (next + n) % kRing;
      if (!pending[i]) continue;
      GLuint ready = 0;
      get_uiv(id[i], GL_QUERY_RESULT_AVAILABLE, &ready);
      if (!ready && !wait) return; // in order: a later one is not ready either
      uint64_t ns = 0;
      get_u64v(id[i], GL_QUERY_RESULT, &ns);
      pending[i] = false;
      GLint d = 0;
      glGetIntegerv(kDisjoint, &d);
      if (d != 0) ++disjoint;
      else sum_ns += ns, ++frames;
    }
  }
  void start() {
    if (!usable) return;
    poll(false);
    if (pending[next]) { // the ring is full: this frame is not queried
      ++skipped;
      return;
    }
    begin(kTimeElapsed, id[next]);
    // A context current on no surface may refuse a query begin with GL_INVALID_OPERATION; a
    // refused begin is taken here, said once, and the timer is off for the run (the stage times
    // do not need it).
    if (const GLenum e = glGetError(); e != GL_NO_ERROR) {
      usable = false;
      LOG("GPU timer: the begin of a TIME_ELAPSED query failed (GL error 0x%x): no timer queries "
          "from here on", e);
      return;
    }
    running = true;
  }
  void stop() {
    if (!running) return;
    end(kTimeElapsed);
    pending[next] = true;
    next = (next + 1) % kRing;
    running = false;
  }
};

// With profile 1 or 2, where the time between two frames shown in the measure window goes. Each interval (from one frame's swaps done to the
// next's) is split into the app's wait for the guest's frames, the replay's stages (profile.h:
// shader builds and texture uploads, the cache misses; read-backs; DisplayTransfer; the rest of
// the replay), the present (the screens' textures and the blit, without the swaps), the swaps,
// and what is left (the loop itself). An interval over kSlowNs took more than one refresh; it is
// counted under its largest part. The parts are CPU time on this thread (CLOCK_MONOTONIC): GPU
// work shows where the CPU waits for it, mostly in the swaps.
struct Causes {
  enum : int { kWait, kShader, kTexture, kReadBack, kTransfer, kReplay, kPresent, kSwap, kOther, kN };
  // ASSUMPTION: the target panel refreshes at 60 Hz (DisplayClock::kRefresh), so an interval
  // over 1.2 refreshes took more than one refresh; flips if its refresh period differs from a
  // whole period.
  static constexpr uint64_t kRefreshNs = uint64_t(DisplayClock::kRefresh),
                            kSlowNs = kRefreshNs + kRefreshNs / 5;
  uint64_t snap[profile::kStages] = {}, snap_count[profile::kStages] = {};
  uint64_t wait = 0, present = 0, swap = 0; // since the last frame shown
  uint64_t last = 0; // when the last frame was shown; 0 before the first
  uint64_t intervals = 0, slow = 0, two = 0, more = 0;
  uint64_t all_ns[kN] = {}, slow_ns[kN] = {}, by_count[kN] = {}, by_ns[kN] = {};
  uint64_t builds = 0, uploads = 0, slow_builds = 0, slow_uploads = 0;
// the intervals between presents of a new picture (a frame whose screens changed
// since the last present, session_screen_changes), in refreshes rounded (1, 2, 3, 4 or more):
// what the motion looks like, where the intervals above count every present, also those that
// show the same picture again.
  uint64_t last_new = 0, pictures[5] = {};
  void picture(uint64_t t) {
    if (last_new != 0) {
      const uint64_t r = (t - last_new + kRefreshNs / 2) / kRefreshNs;
      ++pictures[r < 1 ? 1 : r > 4 ? 4 : r];
    }
    last_new = t;
  }
  void take() {
    memcpy(snap, profile::ns, sizeof snap);
    memcpy(snap_count, profile::count, sizeof snap_count);
    wait = present = swap = 0;
  }
  uint64_t d(int stage) const { return profile::ns[stage] - snap[stage]; }
  void shown(uint64_t t) {
    if (last == 0) {
      last = t;
      take();
      return;
    }
    const uint64_t interval = t - last;
    uint64_t part[kN];
    part[kWait] = wait;
    part[kShader] = d(profile::kShader);
    part[kTexture] = d(profile::kTexUpload);
    part[kReadBack] = d(profile::kGpuWait) + d(profile::kReadColour) + d(profile::kDetileColour) +
                      d(profile::kDepthPass) + d(profile::kDetileDepth);
    part[kTransfer] = d(profile::kTransfer);
    part[kReplay] = d(profile::kParse) + d(profile::kDraw) + d(profile::kDrawArrays) +
                    d(profile::kDrawConfig) + d(profile::kDrawGl) + d(profile::kFlush) +
                    d(profile::kLoad);
    part[kPresent] = present;
    part[kSwap] = swap;
    uint64_t sum = 0;
    for (int c = 0; c < kOther; ++c) sum += part[c];
    part[kOther] = interval > sum ? interval - sum : 0;
    const uint64_t b = profile::count[profile::kShader] - snap_count[profile::kShader];
    const uint64_t u = profile::count[profile::kTexUpload] - snap_count[profile::kTexUpload];
    ++intervals;
    builds += b, uploads += u;
    for (int c = 0; c < kN; ++c) all_ns[c] += part[c];
    if (interval > kSlowNs) {
      ++slow;
      if (interval > 2 * kRefreshNs + kRefreshNs / 5) ++more;
      else ++two;
      int largest = 0;
      for (int c = 1; c < kN; ++c)
        if (part[c] > part[largest]) largest = c;
      ++by_count[largest];
      by_ns[largest] += part[largest];
      for (int c = 0; c < kN; ++c) slow_ns[c] += part[c];
      slow_builds += b, slow_uploads += u;
    }
    last = t;
    take();
  }
  void log() const {
    static const char* const kName[kN] = {"wait", "shader", "texture", "read-back", "transfer",
                                          "replay", "present", "swap", "other"};
    char by[600] = "", all[600] = "", in_slow[600] = "";
    for (int c = 0; c < kN; ++c) {
      size_t n = strlen(by);
      snprintf(by + n, sizeof by - n, "%s%s %llu/%.1f", c ? ", " : "", kName[c],
               (unsigned long long)by_count[c], double(by_ns[c]) / 1e6);
      n = strlen(all);
      snprintf(all + n, sizeof all - n, "%s%s %.1f", c ? ", " : "", kName[c], double(all_ns[c]) / 1e6);
      n = strlen(in_slow);
      snprintf(in_slow + n, sizeof in_slow - n, "%s%s %.1f", c ? ", " : "", kName[c],
               double(slow_ns[c]) / 1e6);
    }
    LOG("MEASURE causes: %llu intervals between frames shown, %llu over %.1f ms (%llu of two "
        "refreshes, %llu of more); by their largest part, count/ms of that part: %s",
        (unsigned long long)intervals, (unsigned long long)slow, double(kSlowNs) / 1e6,
        (unsigned long long)two, (unsigned long long)more, by);
    LOG("MEASURE causes: ms in the slow intervals: %s; shader builds %llu, texture uploads %llu",
        in_slow, (unsigned long long)slow_builds, (unsigned long long)slow_uploads);
    LOG("MEASURE causes: ms in all intervals: %s; shader builds %llu, texture uploads %llu", all,
        (unsigned long long)builds, (unsigned long long)uploads);
  }
};

// With profile 1 or 2, one "WINDOW" line a second of the measure window, so that a burst of
// underruns can be placed and attributed: the replay's stages, the wait for the guest's frames,
// the present, the swaps and the longest interval between two frames shown. Each screen's new
// pictures on the display against the guest's VBlanks (ontime.h) are counted when their present
// time became known. The window's last part (from the last whole second to the window's end, or
// to the run's end when that comes first) has its WINDOW line too.
// The sound between two readings of the sink's counts: the time stretcher's ratio (input samples
// a sample played, 1 at full speed) and what waited ahead of the stream's buffer, ms.
double audio_ratio(const audio::Counts& from, const audio::Counts& to) {
  const uint64_t out = to.src_out - from.src_out;
  // A reopened stream starts the counts over: that reading says nothing.
  if (out == 0 || to.src_out < from.src_out) return 1.0;
  return double(int64_t(to.src_in - from.src_in)) / double(out);
}
double audio_delay_ms(const audio::Counts& from, const audio::Counts& to) {
  const uint32_t n = to.ahead_n - from.ahead_n;
  return n == 0 ? 0.0 : double(to.ahead_sum - from.ahead_sum) / n * 1e3 / boundary::kAudioRate;
}

struct Window {
  static constexpr uint64_t kNs = 1000000000ull;
  uint64_t next = 0, longest = 0, last_shown = 0;
  uint32_t from_k = 0;
  uint64_t snap[profile::kStages] = {}, snap_count[profile::kStages] = {};
  uint64_t wait = 0, present = 0, swap = 0; // app stages since the window began
  audio::Counts a0;
  ontime::Counts v0[2]; // the screens' counts at the window's start
  // The displays' measured refresh periods at the window's start (DisplayClock), and the guest's
  // VBlanks: the newest frame received and its publish time (got), at the window's start and now.
  // A frame is a VBlank pair (runtime/hle/threads.cpp idle_vblank, once per pair). The rate
  // counts one screen's VBlanks over the publish times' span.
  int64_t period0_ns[2] = {};
  uint64_t period0_n[2] = {};
  uint32_t got_k = 0, k0 = 0;
  uint64_t got_pub = 0, pub0 = 0;
  void got(uint32_t k, uint64_t pub) { got_k = k, got_pub = pub; }
  // The sink's callback times at this second's start and at the measure window's (all0, set by
  // start_all), and the largest of the seconds logged since then (cbtime.h).
  uint32_t cb0[cbtime::kBuckets] = {}, all0[cbtime::kBuckets] = {}, cb_now[cbtime::kBuckets] = {};
  uint32_t cb_max_all = 0;
  void start_all(bool sound) {
    cb_max_all = 0;
    if (sound) audio::callback_times(all0), audio::callback_max_take();
  }
  void begin(uint64_t t, uint32_t k, bool sound, const DisplayClock& clock) {
    next = t + kNs, longest = 0, from_k = k, wait = present = swap = 0;
    memcpy(snap, profile::ns, sizeof snap);
    memcpy(snap_count, profile::count, sizeof snap_count);
    if (sound) a0 = audio::counts(), audio::callback_times(cb0);
    for (int i = 0; i < 2; ++i) v0[i] = clock.screen[i].vblank;
    for (int i = 0; i < 2; ++i)
      period0_ns[i] = clock.screen[i].period_ns, period0_n[i] = clock.screen[i].period_n;
    k0 = got_k, pub0 = got_pub;
  }
  void shown(uint64_t t) {
    if (last_shown != 0 && t - last_shown > longest) longest = t - last_shown;
    last_shown = t;
  }
  double ms(int stage) const { return double(profile::ns[stage] - snap[stage]) / 1e6; }
  void log(uint64_t t, uint64_t since, uint32_t k, bool sound, const DisplayClock& clock) {
    const ledger::Sheet sheet = ledger::render().take(); // before any of this line's own work
    audio::Counts a;
    cbtime::Stats cb;
    uint32_t cb_max = 0;
    if (sound) {
      a = audio::counts();
      audio::callback_times(cb_now);
      cb = cbtime::stats(cb_now, cb0);
      cb_max = audio::callback_max_take();
      if (cb_max > cb_max_all) cb_max_all = cb_max;
    }
    const ontime::Counts v[2] = {clock.screen[0].vblank.since(v0[0]),
                                 clock.screen[1].vblank.since(v0[1])};
    double period[2]; // ms, 0 when no interval was measured
    uint64_t refreshes[2];
    for (int i = 0; i < 2; ++i) {
      refreshes[i] = clock.screen[i].period_n - period0_n[i];
      period[i] = refreshes[i] == 0 ? 0.0
                  : double(clock.screen[i].period_ns - period0_ns[i]) / 1e6 / double(refreshes[i]);
    }
    const uint32_t vblanks = got_k - k0; // one screen's VBlanks: one per frame (above)
    const double span = double(got_pub - pub0) / 1e9;
// the second's slow texture misses (profile.h), before its WINDOW line.
    for (uint32_t i = 0; i < profile::tex_slow_n; ++i) {
      char line[700];
      profile::format_tex_miss(line, sizeof line, profile::tex_slow[i]);
      LOG("%s", line);
    }
    if (profile::tex_slow_lost != 0) LOG("TEXMISS: %u more not kept", profile::tex_slow_lost);
    profile::tex_slow_n = profile::tex_slow_lost = 0;
    profile::tex_mem_mark();
    LOG("WINDOW %.0f s: guest frames %u-%u; audio read %u, underruns %u, silence %llu; ms wait "
        "%.1f parse %.1f draw %.1f (%llu draws: arrays %.1f config %.1f gl %.1f rest %.1f) flush "
        "%.1f load %.1f read-back %.1f transfer %.1f shader %.1f "
        "(%llu) texture %.1f (%llu) present %.1f swap %.1f; longest interval %.1f ms; on the "
        "display top: on time %llu, late %llu (2+ %llu), early %llu, load pauses %llu; bottom: on "
        "time %llu, late %llu (2+ %llu), early %llu, load pauses %llu; audio callback us p50 %u p95 "
        "%u max %u (%u callbacks); display refresh top %.5f ms (%llu), bottom %.5f ms (%llu); "
        "guest VBlanks %.4f a second (%u); audio stretch ratio %.3f, delay %.1f ms",
        double(t - since) / 1e9, from_k, k, a.read - a0.read, a.underruns - a0.underruns,
        (unsigned long long)(a.silent - a0.silent), double(wait) / 1e6, ms(profile::kParse),
        ms(profile::kDraw) + ms(profile::kDrawArrays) + ms(profile::kDrawConfig) +
            ms(profile::kDrawGl),
        (unsigned long long)(profile::count[profile::kDraw] - snap_count[profile::kDraw]),
        ms(profile::kDrawArrays), ms(profile::kDrawConfig), ms(profile::kDrawGl),
        ms(profile::kDraw), ms(profile::kFlush), ms(profile::kLoad),
        ms(profile::kGpuWait) + ms(profile::kReadColour) + ms(profile::kDetileColour) +
            ms(profile::kDepthPass) + ms(profile::kDetileDepth),
        ms(profile::kTransfer), ms(profile::kShader),
        (unsigned long long)(profile::count[profile::kShader] - snap_count[profile::kShader]),
        ms(profile::kTexUpload),
        (unsigned long long)(profile::count[profile::kTexUpload] - snap_count[profile::kTexUpload]),
        double(present) / 1e6, double(swap) / 1e6, double(longest) / 1e6,
        (unsigned long long)v[0].on_time, (unsigned long long)v[0].late,
        (unsigned long long)v[0].late2, (unsigned long long)v[0].early,
        (unsigned long long)v[0].pauses, (unsigned long long)v[1].on_time,
        (unsigned long long)v[1].late, (unsigned long long)v[1].late2,
        (unsigned long long)v[1].early, (unsigned long long)v[1].pauses, cb.p50, cb.p95, cb_max,
        cb.count, period[0], (unsigned long long)refreshes[0], period[1],
        (unsigned long long)refreshes[1], span > 0 ? double(vblanks) / span : 0.0, vblanks,
        audio_ratio(a0, a), audio_delay_ms(a0, a));
// The render thread's whole wall second by part, with its CPU time (ledger.h); the replay's
// stages are the ones the WINDOW line shows. Its own line, so that WINDOW's fields keep their
// places.
    uint64_t stage_ns = 0;
    for (int i = 0; i < profile::kStages; ++i) stage_ns += profile::ns[i] - snap[i];
    char led[900];
    ledger::format(led, sizeof led, double(t - since) / 1e9, sheet, double(stage_ns) / 1e6);
    LOG("%s", led);
    if (blocked::on) {
      blocked::format(led, sizeof led, unsigned(double(t - since) / 1e9 + 0.5));
      LOG("%s", led);
      blocked::reset();
    }
  }
// the callback over the measure window, for the MEASURE audio line (after the last
// part's log).
  cbtime::Stats all(bool sound) {
    if (!sound) return cbtime::Stats();
    const uint32_t m = audio::callback_max_take(); // since the last second's line, if any
    if (m > cb_max_all) cb_max_all = m;
    audio::callback_times(cb_now);
    return cbtime::stats(cb_now, all0);
  }
};

// One run, from the boundary to the END line: play() takes what the run needs and fills this
// in as far as it gets; finish() ends all of it. run() calls the two in a row, so every way out
// of play() - a start-up failure or the end of the frames - goes through finish(): the sink is
// stopped and the guest is ended and waited for.
struct Run {
  boundary::Map m;
  bool sink = false; // audio::open succeeded: finish stops (closes) the stream
  bool sound = false; // the stream plays the ring (started, audio_consumer set)
  Session* session = nullptr;
  pid_t child = -1; // the guest, once posix_spawn has started it
  bool exited = false; // waited for (code is its end)
  int code = -1;
  uint32_t k = 0; // frames read
  uint32_t shot_done = 0; // --shot: bit i, screen i's picture was written
  bool ok = true;
// The run ended because the activity did; the guest's frames still in the queue when it
// stopped were never read and are counted, not failed (finish).
  bool stopped_by_app = false;
  uint32_t discarded = 0;
// The app's waits for a frame (from the moment it asks for the next frame until it has it; its
// own work on a frame does not count), the first one and the longest after it.
  uint64_t first_wait_ns = 0, longest_wait_ns = 0;
// The pauses (park), their time, and the guest's waits that timed out in them (it waits on the
// full frame queue then, which the run's timeouts count too).
  uint32_t pauses = 0, pause_guest_timeouts = 0, pause_audio_timeouts = 0;
  uint64_t paused_ns = 0;
  char ended[160] = ""; // why the run ended, for the END line
  char stop[256] = ""; // the replay's line when a frame did not replay
// The kinds of draw left out the player has been told of (tell_left_out).
  uint32_t kinds_told = 0;
// Frames replayed and not shown because a newer one was ready, and how many in a row up to now.
  uint32_t skipped = 0, skipped_in_row = 0;
// Rule 4: frames not shown because their screens were those already shown; the replay's count
// of screen changes at the last present (session_screen_changes), and whether the next frame
// must be shown whatever it holds (none shown yet, or the app is back from a pause with new
// surfaces).
  uint32_t unchanged = 0, changes_shown = 0;
  bool must_show = true;
// Each screen's own count of changes (session_screen_changes_of) at its last present.
  uint32_t shown_of[2] = {0, 0};
// The game's own new pictures (ontime.h): the replay's count of screen changes at the last frame
// that changed them, and that frame.
  uint32_t changes_seen = 0, game_frame = 0;
  uint32_t top_seen = 0, top_frame = 0;
// The sound after the last resume (wake_audio): its phase, when the resume was, and the presents
// in the 3 s after it - shown, and left out by the guard.
  int wake = 0; // WakePhase, kWakeOff
  uint32_t wake_streak = 0, wake_underruns = 0;
  audio::Counts wake_from; // the sink's counts at the resume
  uint64_t resumed_ns = 0;
  uint32_t wake_shown = 0, wake_skipped = 0;
  uint32_t wake_held = 0; // presents left out because a display held its pictures
  bool wake_counted = true; // the 3 s count logged (true: no resume yet)
// The render thread's nice value before the wake raised it (wake_nice), and whether it is
// raised now.
  int nice_before = 0;
  bool nice_raised = false;
// The render thread's nice value before the run lowered it (run_nice), and whether it is
// lowered now.
  int run_nice_before = 0;
  bool run_nice_set = false;
// The render thread's mask before run_cores pinned it, and whether it is.
  cpu_set_t run_cores_before;
  bool run_cores_set = false;
// The state this run starts from ("" none) and its frame (the first the guest publishes);
// <files>/states ("" when private_dir refused it); the guest's log; the player's request still
// open (count << 8 | kind as app_state holds it, 0 none) and its directory; the last renderer
// ask's frame and, when the app did not write its part, why; the state a load the guest took
// starts the next run from (run()).
  char from[1300] = "";
  uint32_t first = 0;
  char states[1200] = "";
  char guest_log[1400] = "";
  uint32_t state_req = 0;
  char state_dir[1300] = "";
  uint32_t ask_frame = 0;
  char ask_why[300] = "";
  char load_next[1300] = "";
// The guest's "guest: title <name>" line goes to logcat once (title_step).
  bool title_logged = false;
  uint32_t title_tries = 0;
};
// Frames in a row not shown at most (play(): the newest ready frame is shown), one limit a rule.
// Rule 4's counts new pictures only, and is 1: a picture cost 5 to 7 ms to show and about 40 ms
// to draw, so leaving more out cannot catch up a replay that stays behind. Measured on the RG DS,
// first screens, 12 s runs, pictures shown a second at limit 3 and limit 1: at 2x 11.0 and 20.0
// (guest frames 43.6 and 40.1), at 1x 12.7 and 23.2 (guest frames 50.4 and 46.4).
constexpr uint32_t kMaxSkippedNewest = 3;
constexpr uint32_t kMaxSkippedChanged = 1;

// When a frame just replayed is not presented (--ei skip):
//   0 newest (rule 0)     a newer frame is published; at most kMaxSkippedNewest in a row
//   4 changed             the frame's screens are the ones the last present showed (no
//                         DisplayTransfer or write into a screen since, replay.h
//                         session_screen_changes()): it is not shown, whatever is published,
//                         since a present would show the same picture again; a frame with a new
//                         picture is skipped only while two or more newer frames are published,
//                         at most kMaxSkippedChanged in a row, and never when overdue.
// Rule 0 leaves a frame unshown only while a newer one is published, so the last frame of a
// stretch the app keeps up with is shown; rule 4 leaves out an unchanged last frame, whose
// picture is on the screens already. The removed rules 1-3 are refused by number.
enum SkipRule : int { kSkipNewest = 0, kSkipChanged = 4 };
constexpr int kSkipRules = 5; // the numbers 0-4, of which 1-3 are refused
const char* const kSkipName[kSkipRules] = {"newest", "", "", "", "changed"};

} // namespace

// Whether the frame just replayed goes unshown: `newer` frames after it are published,
// `in_row` frames before it in a row went unshown (rule 4: of those with a new picture),
// `changed`: its screens are not the ones the last present showed (rule 4 only). Outside the
// anonymous namespace so that tests/app/t_app.cpp checks both rules case by case (skip-rules).
bool skip_present(int rule, uint32_t newer, uint32_t in_row, bool changed, bool overdue) {
  if (rule == kSkipChanged)
    return !changed || (!overdue && newer >= 2 && in_row < kMaxSkippedChanged);
  return newer >= 1 && in_row < kMaxSkippedNewest;
}

// input.h: the player's savestate chord (the UI thread); the render thread takes it (state_step).
void state_want(uint32_t kind) { g_state_want.store(kind); }

// The sound after a pause (wake_audio). Two answers from the moment the run is back (park()):
//   fill   the stream stays paused and the guest may fill the whole ring (audio_high_water =
//          kAudioRingFrames, which the guest reads at every wait: boundary.h write_audio). It
//          starts once kWakeFillTarget frames are in the ring, or kWakeFillCapNs after the
//          resume (a guest that makes no sound). The guest never waits at the mark in the fill
//          (target < ring), so no frame is needed to end it.
//   drain  the stream plays; the mark stays at the ring's size, so the guest goes on making
//          sound while the cushion is played, until the ring is below the app's mark
//          (audiohw): then the mark is the app's again.
//   guard  the cushion is gone; it ends as soon as the sound has recovered: kWakeRecovered steps
//          in a row (one step per frame read) with no underrun and the ring at least half its
//          mark.
// Audio first, in all three phases: while the ring is below its mark a frame is replayed (every
// record must be) but not presented when a newer frame is published. Every phase ends
// kWakeCapNs after the resume at the latest, with the app's mark.
// Outside the anonymous namespace so that tests/app/t_app.cpp checks it case by case (wake-audio).
enum WakePhase : int { kWakeOff = 0, kWakeFill, kWakeDrain, kWakeGuard };
struct WakeStep {
  int phase;
  bool start; // start the stream now
  uint32_t high_water; // the guest's mark from now on
  uint32_t streak; // guard: steps in a row with the ring at its mark
};
// ASSUMPTION: 20 frames (with the stream's own buffer filled from them at the start) carry the
// sound over the slow phase after a resume, and 30 guard steps at half the mark mean recovery;
// the fill cap is 500 ms and every phase ends within 3 s. Flips if underruns after the stream
// starts come back or a wake needs longer.
constexpr uint32_t kWakeFillTarget = 20, kWakeRecovered = 30;
constexpr uint64_t kWakeFillCapNs = 500000000ull, kWakeCapNs = 3000000000ull;
// `unread`: audio frames written and not read; `ring`: kAudioRingFrames; `mark`: the app's
// high-water mark; `since`: ns since the resume;
// `streak`: the last step's; `underran`: the sink has had an underrun since the last step.
WakeStep wake_audio(int phase, uint32_t unread, uint32_t ring, uint32_t mark, uint64_t since,
                    uint32_t streak, bool underran) {
  switch (phase) {
    case kWakeFill:
      if (unread >= kWakeFillTarget || since >= kWakeFillCapNs)
        return {since >= kWakeCapNs ? kWakeOff : kWakeDrain, true,
                since >= kWakeCapNs ? mark : ring, 0};
      return {kWakeFill, false, ring, 0};
    case kWakeDrain:
      if (since >= kWakeCapNs) return {kWakeOff, false, mark, 0};
      if (unread < mark) return {kWakeGuard, false, mark, 0};
      return {kWakeDrain, false, ring, 0};
    case kWakeGuard: {
      const uint32_t n = !underran && unread * 2 >= mark ? streak + 1 : 0;
      if (since >= kWakeCapNs || n >= kWakeRecovered) return {kWakeOff, false, mark, 0};
      return {kWakeGuard, false, mark, n};
    }
    default:
      return {kWakeOff, false, mark, 0};
  }
}
// Whether audio first leaves the frame just replayed unshown: after a resume (any phase but off),
// the ring below its mark, a newer frame published, and the frame not one that must be shown (the
// first on new surfaces).
bool wake_skip_present(int phase, uint32_t unread, uint32_t mark, uint32_t newer, bool must_show) {
  return phase != kWakeOff && unread < mark && newer >= 1 && !must_show;
}

// the end log's name added to the player's line `text` (a string in a buffer
// of `size` bytes): " The log: <path>." when that fits whole, else " The log: <file name> in
// the logs folder." (the name is at most 21 bytes, end_log.h), else nothing - never a cut path.
// Copied by length, so the compiler sees no format that could be cut (-Wformat-truncation).
void append_log_path(char* text, size_t size, const char* path) {
  const char* name = strrchr(path, '/');
  name = name != nullptr ? name + 1 : path;
  const char* const parts[2][3] = {{" The log: ", path, "."},
                                   {" The log: ", name, " in the logs folder."}};
  const size_t n = strlen(text);
  for (const auto& p : parts) {
    const size_t len[3] = {strlen(p[0]), strlen(p[1]), strlen(p[2])};
    if (n + len[0] + len[1] + len[2] >= size) continue;
    char* at = text + n;
    for (int i = 0; i < 3; ++i) memcpy(at, p[i], len[i]), at += len[i];
    *at = '\0';
    return;
  }
}

namespace {

void end(Run& r, const char* why) {
  r.ok = false;
  snprintf(r.ended, sizeof r.ended, "%s", why);
}

// A line for the player about a state: logged ("state: ...") and kept for the platform (g_note).
__attribute__((format(printf, 1, 2))) void note(const char* fmt, ...) {
  char line[sizeof g_note];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  LOG("state: %s", line);
  std::lock_guard<std::mutex> l(g_note_mu);
  snprintf(g_note, sizeof g_note, "%s", line);
  ++g_note_seq;
}

// A short line over the running game (menu.h paint_toast; present() draws it): the render thread's.
__attribute__((format(printf, 1, 2))) void toast(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_toast, sizeof g_toast, fmt, ap);
  va_end(ap);
  LOG("toast: %s", g_toast);
  g_toast_until = now_ns() + kToastNs;
  ++g_toast_seq;
}

// A log of run `r` in g_opt.logs - the end of its guest's log and `line` under the heading
// `label` - with its path in `path`; false when the folder is refused or the write fails, logged
// ("end log: not written") and nothing else changed.
bool write_log(const Run& r, const char* line, const char* label, char* path, size_t path_size) {
  if (g_opt.logs[0] == '\0') return false;
  char why[300];
  const bool dir_ok = g_opt.shared_save[0] != '\0'
                          ? shared_save_dir_at(g_opt.logs, why, sizeof why)
                          : private_dir(g_opt.logs, why, sizeof why) != PrivateDir::kRefused;
  if (!dir_ok) {
    LOG("end log: not written: %s refused: %s", g_opt.logs, why);
    return false;
  }
  if (!end_log_write(g_opt.logs, r.guest_log, line, time(nullptr), path, path_size, why,
                     sizeof why, label)) {
    LOG("end log: not written: %s", why);
    return false;
  }
  LOG("end log: %s", path);
  if (why[0] != '\0') LOG("end log: %s", why);
  return true;
}

// The player's mode: each kind of draw the replay left out since the last call
// (session_left_out_kinds; a kind is its STOP line without the frame) is told once - its STOP
// line to logcat, a log of it in <files>/logs (end_log.h), a short note for the player (g_note)
// and a line over the game (toast). The run goes on.
#ifdef MSR_PLAYER_MODE
void tell_left_out(Run& r) {
  const uint32_t kinds = session_left_out_kinds(r.session);
  for (; r.kinds_told < kinds; ++r.kinds_told) {
    const char* stop = session_left_out_line(r.session, r.kinds_told);
    char line[400], path[1300];
    snprintf(line, sizeof line, "%s (player mode: the draw is left out, the game plays on)", stop);
    LOG("%s", line);
    const bool logged = write_log(r, line, "the renderer's STOP, left out", path, sizeof path);
    const char* name = logged ? strrchr(path, '/') : nullptr;
    char text[sizeof g_note];
    snprintf(text, sizeof text, "Part of the picture is missing: the renderer cannot draw it yet; "
             "the game goes on. %s%s", logged ? "The log: " : "", logged && name ? name + 1 : "");
    LOG("note: %s", text);
    toast("Part of the picture is missing.");
    std::lock_guard<std::mutex> l(g_note_mu);
    snprintf(g_note, sizeof g_note, "%s", text);
    ++g_note_seq;
  }
}
#endif

// The guest's last line that starts with `prefix` in its log (the end of `path`, at most 64 KiB
// read), without the prefix, into out; "" when there is none. The guest writes its lines
// line-buffered (runtime/guest/main.cpp): its "guest: STOP " line before it exits (runtime/hle/svc.cpp,
// hle_stop).
void last_guest_line(const char* path, const char* prefix, char* out, size_t size) {
  out[0] = '\0';
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  static char buf[65536 + 1];
  struct stat st;
  off_t at = fstat(fd, &st) == 0 && st.st_size > 65536 ? st.st_size - 65536 : 0;
  const ssize_t n = pread(fd, buf, sizeof buf - 1, at);
  close(fd);
  if (n <= 0) return;
  buf[n] = '\0';
  const size_t plen = strlen(prefix);
  const char* last = nullptr;
  for (const char* p = buf; (p = strstr(p, prefix)) != nullptr; p += plen)
    if (p == buf || p[-1] == '\n') last = p;
  if (last == nullptr) return;
  last += plen;
  const char* e = strchr(last, '\n');
  const size_t len = e != nullptr ? size_t(e - last) : strlen(last);
  snprintf(out, size, "%.*s", int(len < size ? len : size - 1), last);
}

// The guest prints its title row once, before its first frame (runtime/guest/main.cpp); the guest
// writes only to its log, so the app copies the line to logcat at the first turns of the frame
// loop. A guest without a row prints none: after kTitleTries turns the app stops looking.
void title_step(Run& r) {
  constexpr uint32_t kTitleTries = 30;
  if (r.title_logged || r.title_tries >= kTitleTries) return;
  ++r.title_tries;
  char line[100];
  last_guest_line(r.guest_log, "guest: title ", line, sizeof line);
  if (line[0] == '\0') return;
  r.title_logged = true;
  LOG("guest: title %s", line);
  g_menu.region = menu::region_of_title(line); // the languages the menu offers (menu.h)
}

// At each turn of the frame loop: the guest's answer to the open request, then the player's new
// one. One request at a time (boundary.h, "Savestates"): a new one while one is open is refused
// here. A refusal never ends the run; a load the guest took ends this guest (exit 7), and the
// frame loop's end takes it (play, kStopped).
void state_step(Run& r, boundary::Control& c) {
  if (r.state_req != 0) {
    const uint32_t a = boundary::load(c.guest_state);
    if ((a >> 8) == (r.state_req >> 8) && (a & 0xFF) != boundary::kStateLoading) {
      const bool save = (r.state_req & 0xFF) == boundary::kStateSave;
      if ((a & 0xFF) == boundary::kStateSaved) {
        note("saved: %s at frame %u", r.state_dir, r.ask_frame);
        toast("Saved: %s", strrchr(r.state_dir, '/') + 1);
      } else {
        char why[300];
        if (save && r.ask_why[0] != '\0') snprintf(why, sizeof why, "%s", r.ask_why);
        else last_guest_line(r.guest_log, "guest: STATE ", why, sizeof why);
        note("%s refused: %s", save ? "save" : "load",
             why[0] != '\0' ? why : "(guest.log has no STATE line)");
        toast("%s refused. The game goes on.", save ? "Save" : "Load");
      }
      r.state_req = 0;
    }
  }
  const uint32_t word = g_state_want.exchange(0);
  const uint32_t want = word & 0xFF, slot = word >> 8; // slot 0: the chords' kQuickState
  // Only a save or a load is ever written: a kind-0 request would be taken and never answered.
  if (want != boundary::kStateSave && want != boundary::kStateLoad) return;
  const char* what = want == boundary::kStateSave ? "save" : "load";
  if (r.state_req != 0) return note("%s refused: the last request is not answered yet", what);
  if (r.states[0] == '\0')
    return note("%s refused: the states directory was refused at the start", what);
  if (slot == 0) snprintf(r.state_dir, sizeof r.state_dir, "%s/%s", r.states, kQuickState);
  else snprintf(r.state_dir, sizeof r.state_dir, "%s/slot%u", r.states, unsigned(slot));
  r.ask_why[0] = '\0';
  if (!boundary::request_state(c, want, r.state_dir))
    return note("%s refused: %s is longer than the boundary's %u bytes", what, r.state_dir,
                boundary::kStatePathBytes - 1);
  r.state_req = __atomic_load_n(&c.app_state, __ATOMIC_RELAXED); // the app's own word
  LOG("state: %s of %s asked after frame %u", what, r.state_dir, r.k);
}

// The threads the sound after a wake depends on - this render thread, which replays every frame
// the guest waits on, and every thread of the guest - run at nice kWakeNice while the wake is in
// progress. A failure is logged and changes nothing else. Restored 3 s after the resume and at the
// run's end.
// ASSUMPTION: an app may lower its own threads' nice to -16 on the target device, and -16 leaves
// the audio sink's callback thread an equal share; flips if setpriority fails or underruns after
// the start come back.
constexpr int kWakeNice = -16;
void wake_nice(Run& r, bool raise) {
  if (raise == r.nice_raised) return;
  int value = r.nice_before;
  if (raise) {
    errno = 0;
    const int now = getpriority(PRIO_PROCESS, id_t(gettid()));
    if (errno != 0 || now <= kWakeNice) return; // already as high (or unknown): left alone
    r.nice_before = now, value = kWakeNice;
  }
  int failed = 0, threads = 0, err = 0;
  if (setpriority(PRIO_PROCESS, id_t(gettid()), value) != 0) ++failed, err = errno;
  char dir[64];
  snprintf(dir, sizeof dir, "/proc/%d/task", int(r.child));
  if (DIR* d = r.child > 0 ? opendir(dir) : nullptr) {
    while (const dirent* e = readdir(d)) {
      if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
      ++threads;
      if (setpriority(PRIO_PROCESS, id_t(atoi(e->d_name)), value) != 0) ++failed, err = errno;
    }
    closedir(d);
  }
  r.nice_raised = raise;
  LOG("WAKE nice %d for the render thread and %d guest threads%s%s", value, threads,
      failed != 0 ? ", failed: " : "", failed != 0 ? strerror(err) : "");
}

// The threads' placement for the whole run (--ei place). kPlaceInherit: the render thread and the
// guest keep the nice value they inherit from the activity's thread and only a wake raises them
// (wake_nice). kPlaceNice: the render thread runs the whole run at kRunNice; the guest gets it
// from it (it inherits the nice value of the thread that called posix_spawn, and each thread it
// starts that of the thread that started it) and its main thread is also set to it explicitly
// right after the spawn. kRunNice is kWakeNice, never stronger. A failure is logged and changes
// nothing else; the render thread gets its value back at the run's end (it outlives the run).
// With it, wake_nice finds the threads already at kWakeNice and leaves them alone.
// The values are bits: kPlaceNice | kPlaceCores (3) is both levers.
enum Place { kPlaceInherit = 0, kPlaceNice = 1, kPlaceCores = 2 };
constexpr int kRunNice = kWakeNice;
void run_nice(Run& r, bool on) {
  if (!on) {
    if (!r.run_nice_set) return;
    if (setpriority(PRIO_PROCESS, id_t(gettid()), r.run_nice_before) != 0)
      LOG("PLACE nice: the render thread's %d could not be restored: %s", r.run_nice_before,
          strerror(errno));
    r.run_nice_set = false;
    return;
  }
  if ((g_opt.place & kPlaceNice) == 0 || r.run_nice_set) return;
  errno = 0;
  const int now = getpriority(PRIO_PROCESS, id_t(gettid()));
  if (errno != 0 || now <= kRunNice) {
    LOG("PLACE nice: the render thread's nice is %d already (errno %d): left alone", now, errno);
    return;
  }
  if (setpriority(PRIO_PROCESS, id_t(gettid()), kRunNice) != 0) {
    LOG("PLACE nice %d for the render thread failed: %s", kRunNice, strerror(errno));
    return;
  }
  r.run_nice_before = now, r.run_nice_set = true;
}

// Lever (ii) (kPlaceCores): the render thread alone on core kRenderCore, the guest - its main
// thread, and every thread it starts, which inherits its creator's mask - on the others. An app
// may set the affinity of its own threads and of the child it spawned (sched_setaffinity(2), same
// user). A failure is logged and changes nothing else; the render thread gets its earlier mask
// back at the run's end.
// ASSUMPTION: the target device has 4 cores numbered 0-3 and the system's display threads stay off
// core 3; flips if the render thread's own mask is not cores 0-3 (then nothing is pinned, the
// PLACE line says so) or a system trace shows the display threads on core 3.
constexpr int kCores = 4, kRenderCore = 3;
void run_cores(Run& r, bool on) {
  if (!on) {
    if (!r.run_cores_set) return;
    if (sched_setaffinity(0, sizeof r.run_cores_before, &r.run_cores_before) != 0)
      LOG("PLACE cores: the render thread's mask could not be restored: %s", strerror(errno));
    r.run_cores_set = false;
    return;
  }
  if ((g_opt.place & kPlaceCores) == 0 || r.run_cores_set) return;
  cpu_set_t mine;
  CPU_ZERO(&r.run_cores_before);
  if (sched_getaffinity(0, sizeof r.run_cores_before, &r.run_cores_before) != 0) {
    LOG("PLACE cores: the render thread's mask unreadable: %s", strerror(errno));
    return;
  }
  if (CPU_COUNT(&r.run_cores_before) != kCores || !CPU_ISSET(kRenderCore, &r.run_cores_before)) {
    LOG("PLACE cores: the render thread may run on %d cores, not cores 0-%d: nothing pinned",
        CPU_COUNT(&r.run_cores_before), kCores - 1);
    return;
  }
  CPU_ZERO(&mine);
  CPU_SET(kRenderCore, &mine);
  if (sched_setaffinity(0, sizeof mine, &mine) != 0) {
    LOG("PLACE cores: the render thread on core %d failed: %s", kRenderCore, strerror(errno));
    return;
  }
  r.run_cores_set = true;
}
// The guest's mask, right after the spawn: every core but kRenderCore.
void guest_cores(Run& r) {
  if (!r.run_cores_set) return;
  cpu_set_t g;
  CPU_ZERO(&g);
  for (int c = 0; c < kCores; ++c)
    if (c != kRenderCore) CPU_SET(c, &g);
  const int e = sched_setaffinity(r.child, sizeof g, &g) == 0 ? 0 : errno;
  LOG("PLACE cores: the render thread on core %d, the guest on cores 0-%d%s%s", kRenderCore,
      kCores - 2, e != 0 ? ", failed for the guest: " : "", e != 0 ? strerror(e) : "");
  // Draw-once's plan thread on the guest's cores too: woken on the render thread's core it ran
  // in that thread's place, up to 10 ms at a time (#302).
  session_plan_cpus(r.session, (1u << kRenderCore) - 1);
  static_assert(kRenderCore == kCores - 1);
}

// one step of the sound after a resume (wake_audio), at the top of the frame loop and
// when a wait for a frame timed out: the mark set, the stream started, each change logged.
void wake_step(Run& r, boundary::Control& c) {
  if (r.wake == kWakeOff) return;
  const uint32_t unread = boundary::load(c.audio_written) - boundary::load(c.audio_read);
  const uint64_t since = now_ns() - r.resumed_ns;
  const audio::Counts a = audio::counts();
  const WakeStep w = wake_audio(r.wake, unread, boundary::kAudioRingFrames,
                                uint32_t(g_opt.audio_hw), since, r.wake_streak,
                                a.underruns != r.wake_underruns);
  r.wake_streak = w.streak, r.wake_underruns = a.underruns;
  if (w.high_water != boundary::load(c.audio_high_water)) boundary::store(c.audio_high_water, w.high_water);
  if (w.start) {
    audio::resume();
    LOG("AUDIO after the pause: the stream starts %.0f ms after the resume with %u of %u frames "
        "in the ring, at frame %u", double(since) / 1e6, unread, boundary::kAudioRingFrames, r.k);
  }
  if (w.phase != r.wake && w.phase == kWakeGuard)
    LOG("AUDIO after the pause: the cushion is gone (ring %u, mark %u) %.0f ms after the resume: "
        "while the ring is below its mark a frame is left unshown when a newer one is published", unread, g_opt.audio_hw,
        double(since) / 1e6);
  if (w.phase == kWakeOff)
    LOG("AUDIO after the pause: back to normal %.0f ms after the resume (ring %u, mark %d), at "
        "frame %u; since the resume underruns %u (%llu frames of silence)", double(since) / 1e6,
        unread, g_opt.audio_hw, r.k, a.underruns - r.wake_from.underruns,
        (unsigned long long)(a.silent - r.wake_from.silent));
  r.wake = w.phase;
}

// at the top of the frame loop, while pause has left the screen: the sink is paused
// and the thread waits until resume or the run's end (g_quit). True when it waited.
bool park(Run& r, bool sound, const boundary::Control& c) {
  std::unique_lock<std::mutex> l(g_present_mu);
  if (!g_paused || g_quit) return false;
  const uint64_t t0 = now_ns();
  const uint32_t gt = boundary::load(c.guest_timeouts), at = boundary::load(c.audio_timeouts);
  LOG("PAUSE after frame %u: no frame is read or shown until the app is back; the guest waits on "
      "the full frame queue", r.k);
  l.unlock();
  if (sound) audio::pause();
  l.lock();
  g_resume_cv.wait(l, [] { return !g_paused || g_quit.load(); });
  l.unlock();
  const uint64_t ns = now_ns() - t0;
  ++r.pauses;
  r.paused_ns += ns;
  r.pause_guest_timeouts += boundary::load(c.guest_timeouts) - gt;
  r.pause_audio_timeouts += boundary::load(c.audio_timeouts) - at;
  if (g_quit) {
    LOG("PAUSE ended by the run's end after %llu ms", (unsigned long long)(ns / 1000000ull));
    return true; // finish stops the sink
  }
// the stream starts in play once the ring is filled (wake_audio).
  LOG("RESUME after %llu ms paused, at frame %u; the guest's waits that timed out in the pause: "
      "frame queue %u, audio %u", (unsigned long long)(ns / 1000000ull), r.k,
      boundary::load(c.guest_timeouts) - gt, boundary::load(c.audio_timeouts) - at);
  return true;
}

// --- The in-game menu (menu.h) ---------------------------------------------------------------
bool menu_pop(int* key) {
  std::lock_guard<std::mutex> l(g_menu_mu);
  if (g_menu_nkeys == 0) return false;
  *key = g_menu_keys[0];
  --g_menu_nkeys;
  memmove(g_menu_keys, g_menu_keys + 1, size_t(g_menu_nkeys) * sizeof g_menu_keys[0]);
  return true;
}

void menu_settings_path(char* path, size_t size) {
  snprintf(path, size, "%s/settings.txt", g_opt.files);
}

// The menu's settings as they now are, into the run. The top screen's size is only kept: the
// render targets are made at a run's start.
void menu_apply(const menu::State& s, int brightness_before) {
  g_counter.store(s.set.counter != 0);
  input_dead_zone(s.set.dead_zone);
  if (s.brightness >= 0 && s.brightness != brightness_before)
    platform::set_brightness(s.brightness);
}

// What the menu shows of the run: the clock, the battery, the slots and the info page.
void menu_view(const Run& r, const Screen* screen, menu::View* v) {
  *v = menu::View();
  const time_t now = time(nullptr);
  struct tm tm;
  if (now > 0 && localtime_r(&now, &tm) != nullptr)
    strftime(v->clock, sizeof v->clock, "%H:%M", &tm);
  v->battery = platform::battery();
  v->render_now = g_menu_render_now;
  v->language_now = g_menu_language_now;
  v->language_auto = menu::language_of(g_menu.region, g_opt.language);
  for (int i = 0; i < menu::kSlots && r.states[0] != '\0'; ++i) {
    char dir[1300];
    struct stat st;
    snprintf(dir, sizeof dir, "%s/slot%d", r.states, i + 1);
    if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && localtime_r(&st.st_mtime, &tm) != nullptr)
      strftime(v->slot[i], sizeof v->slot[i], "%m-%d %H:%M", &tm);
  }
  int n = 0;
  char version[40] = "";
  char path[1300];
  snprintf(path, sizeof path, "%s/VERSION", g_opt.libs);
  if (FILE* f = fopen(path, "r")) {
    if (fgets(version, sizeof version, f) != nullptr) version[strcspn(version, "\n")] = '\0';
    fclose(f);
  }
  version[strcspn(version, " ")] = '\0'; // "<git describe> <hash of the files>": the first
  snprintf(v->info[n++], menu::kInfoCols, "MSR %.30s",
           version[0] != '\0' ? version : "(no version file)");
  snprintf(v->info[n++], menu::kInfoCols, "Top screen %ux%u, bottom %ux%u", screen[0].tex_h,
           screen[0].tex_w, screen[1].tex_h, screen[1].tex_w);
  snprintf(v->info[n++], menu::kInfoCols, "Frame %u", r.k);
  n++;
  snprintf(v->info[n++], menu::kInfoCols, "Screenshots and settings are in:");
  // The run's folder, as many lines as it needs.
  snprintf(path, sizeof path, "%s", g_opt.files);
  for (size_t at = 0, len = strlen(path); at < len && n < menu::kInfoLines; at += 40)
    snprintf(v->info[n++], menu::kInfoCols, "%.40s", path + at);
}

// Both screens as they are without the menu, top above bottom, into <files>/screenshots/
// msr-<date>-<time>.png (png_store.h). `name` gets the file's name; false with `why`.
bool menu_screenshot(char* name, size_t name_size, const char** why) {
  const Grab& a = g_grab[0];
  const Grab& b = g_grab[1];
  *why = "no picture";
  if (a.px == nullptr || b.px == nullptr) return false;
  const int w = a.w > b.w ? a.w : b.w, h = a.h + b.h;
  uint8_t* rgb = static_cast<uint8_t*>(calloc(size_t(w) * size_t(h), 3));
  *why = "no memory";
  if (rgb == nullptr) return false;
  for (int s = 0; s < 2; ++s) {
    const Grab& g = g_grab[s];
    const int left = (w - g.w) / 2, top = s == 0 ? 0 : a.h;
    for (int y = 0; y < g.h; ++y) { // GL's rows count from the bottom
      const uint8_t* from = g.px + size_t(g.h - 1 - y) * size_t(g.w) * 4;
      uint8_t* to = rgb + (size_t(top + y) * size_t(w) + size_t(left)) * 3;
      for (int x = 0; x < g.w; ++x) memcpy(to + x * 3, from + x * 4, 3);
    }
  }
  char dir[1200], path[1300];
  snprintf(dir, sizeof dir, "%s/screenshots", g_opt.files);
  mkdir(dir, 0755);
  const time_t now = time(nullptr);
  struct tm tm = {};
  localtime_r(&now, &tm);
  char stamp[32];
  strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
  snprintf(name, name_size, "msr-%s.png", stamp);
  snprintf(path, sizeof path, "%s/%s", dir, name);
  const bool ok = png_store::write(path, rgb, uint32_t(w), uint32_t(h));
  free(rgb);
  *why = "the file cannot be written";
  LOG("MENU screenshot %s: %s, %dx%d", path, ok ? "written" : "FAIL not written", w, h);
  return ok;
}

// At the top of the frame loop, while the menu is open: no frame is read (the guest waits on the
// full frame queue, as in a pause, and the sink is paused), the screens keep their last pictures
// and the menu is drawn over them, again after each key and when the clock's minute changes.
// True when it held the run. *state gets a savestate's request the player chose (the menu closes
// first: the guest must run to answer it), 0 none.
bool menu_hold(Run& r, bool sound, const boundary::Control& c, EGLDisplay display,
               EGLContext context, Screen* screen, GLuint program, GLuint vao, DisplayClock& clock,
               uint32_t* state) {
  *state = 0;
  if (!g_menu_open.load()) return false;
  menu::State& s = g_menu;
  const menu::Settings before = s.set;
  s.open = true, s.page = 0, s.sel = menu::kResume, s.confirm = false, s.message[0] = '\0';
  s.set.counter = g_counter.load() ? 1 : 0; // R3 may have changed it
  s.brightness = platform::brightness();
  s.sizes = platform::chooses_size();
  const uint64_t t0 = now_ns();
  const uint32_t gt = boundary::load(c.guest_timeouts), at = boundary::load(c.audio_timeouts);
  LOG("MENU opened after frame %u: no frame is read until it closes; the guest waits on the full "
      "frame queue", r.k);
  if (sound) audio::pause();
  // Both screens' last pictures presented again, with what g_overlay and g_grab ask for. Under
  // g_present_mu.
  auto show = [&] {
    for (int i = 0; i < 2; ++i) {
      uint32_t rows = 0, tex_w = 0, tex_h = 0;
      const GLuint image = session_screen_texture(r.session, i, &rows, &tex_w, &tex_h);
      if (image == 0) continue;
      uint64_t swap = 0, buffer = 0;
      if (!present(display, context, screen[i], image, rows, tex_w, tex_h, program, vao, i, &swap,
                   clock, false, &buffer, nullptr))
        LOG("FAIL present display %d under the menu: EGL error 0x%x", g_opt.display[i],
            eglGetError());
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
  };
  bool dirty = true, shot = false;
  char clock_shown[sizeof(menu::View::clock)] = "";
  while (!g_quit && s.open) {
    int k;
    while (s.open && menu_pop(&k)) {
      if (k < 0 || k >= menu::kKeys) continue;
      const int brightness = s.brightness;
      dirty = true;
      switch (menu::key(s, menu::Key(k))) {
        case menu::kClose:
          s.open = false;
          break;
        case menu::kSave:
          *state = boundary::kStateSave | uint32_t(s.slot) << 8;
          s.open = false;
          break;
        case menu::kLoad: {
          char dir[1300];
          struct stat st;
          snprintf(dir, sizeof dir, "%s/slot%d", r.states, s.slot);
          if (r.states[0] != '\0' && stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) {
            *state = boundary::kStateLoad | uint32_t(s.slot) << 8;
            s.open = false;
          } else {
            char line[48];
            snprintf(line, sizeof line, "Slot %d is empty.", s.slot);
            menu::say(s, line);
          }
          break;
        }
        case menu::kShot:
          shot = true;
          break;
        case menu::kQuit:
          LOG("MENU: the player ends the game");
          g_quit_why.store(kMenuQuit);
          g_quit.store(true);
          s.open = false;
          break;
        case menu::kSetting:
          menu_apply(s, brightness);
          break;
        default:
          break;
      }
    }
    if (!s.open) break;
    menu::View v;
    menu_view(r, screen, &v);
    if (strcmp(v.clock, clock_shown) != 0) dirty = true;
    {
      std::unique_lock<std::mutex> l(g_present_mu);
      if (g_paused) { // the lid: the surfaces are gone; the menu is drawn again on the new ones
        g_resume_cv.wait(l, [] { return !g_paused || g_quit.load(); });
        dirty = true;
        continue;
      }
      if (shot) {
        shot = false;
        g_overlay.menu = false;
        g_grab[0].due = g_grab[1].due = true;
        show();
        char name[64];
        const char* why = "";
        char line[sizeof s.message];
        if (menu_screenshot(name, sizeof name, &why)) snprintf(line, sizeof line, "Saved %.48s", name);
        else snprintf(line, sizeof line, "No screenshot: %s.", why);
        menu::say(s, line);
        dirty = true;
      }
      if (dirty) {
        const menu::Canvas top = overlay_canvas(0, screen[0].width, screen[0].height);
        const menu::Canvas bottom = overlay_canvas(1, screen[1].width, screen[1].height);
        if (top.w != 0 && bottom.w != 0) {
          menu::paint_top(s, v, top);
          menu::paint_bottom(s, v, bottom);
          overlay_upload(0, context);
          overlay_upload(1, context);
          g_overlay.menu = true, g_overlay.top_is_toast = false;
        }
        if (g_opt.shot > 0) g_shot_menu = g_shot_due[0] = g_shot_due[1] = true;
        show();
        g_shot_menu = false;
        snprintf(clock_shown, sizeof clock_shown, "%s", v.clock);
        dirty = false;
      }
    }
    std::unique_lock<std::mutex> l(g_menu_mu);
    g_menu_cv.wait_for(l, std::chrono::milliseconds(500),
                       [] { return g_menu_nkeys != 0 || g_quit.load(); });
  }
  s.open = false;
  g_overlay.menu = false;
  {
    std::lock_guard<std::mutex> l(g_menu_mu);
    g_menu_nkeys = 0;
    g_menu_open.store(false);
  }
  if (memcmp(&before, &s.set, sizeof before) != 0) {
    char path[1300];
    menu_settings_path(path, sizeof path);
    LOG("MENU settings %s: %s", path, menu::save(path, s.set) ? "written" : "FAIL not written");
  }
  const uint64_t ns = now_ns() - t0;
  ++r.pauses;
  r.paused_ns += ns;
  r.pause_guest_timeouts += boundary::load(c.guest_timeouts) - gt;
  r.pause_audio_timeouts += boundary::load(c.audio_timeouts) - at;
  LOG("MENU closed after %llu ms, at frame %u%s", (unsigned long long)(ns / 1000000ull), r.k,
      g_quit ? "; the run ends" : "");
  return true;
}

// A run without an input script (the owner's play) is recorded. Makes <files>/recordings (0700),
// deletes the oldest recordings but kRecordKeep - 1, makes the new one named by the start time and
// copies the save directory `save` into it as it is before the guest starts. *dir is the new
// recording's directory; false (and a FAIL line) when there is none: the run then goes on
// unrecorded, the play is not stopped for its record.
bool record_begin(const char* save, char* dir, size_t dir_size) {
  char top[1200], why[128], name[32], base[24];
  snprintf(top, sizeof top, "%s/recordings", g_opt.files);
  if (private_dir(top, why, sizeof why) == PrivateDir::kRefused) {
    LOG("FAIL record: %s refused: %s; the run is not recorded", top, why);
    return false;
  }
  int deleted = 0;
  if (!record_prune(top, kRecordKeep - 1, &deleted))
    LOG("FAIL record: the old recordings in %s could not all be deleted (%d were)", top, deleted);
  record_name(time(nullptr), base, sizeof base);
  for (int i = 1;; ++i) {
    if (i == 1) snprintf(name, sizeof name, "%s", base);
    else snprintf(name, sizeof name, "%s-%d", base, i);
    snprintf(dir, dir_size, "%s/%s", top, name);
    if (mkdir(dir, 0700) == 0) break;
    if (errno != EEXIST || i == 9) {
      LOG("FAIL record: cannot make %s: %s; the run is not recorded", dir, strerror(errno));
      return false;
    }
  }
  char copy[1400];
  snprintf(copy, sizeof copy, "%s/save", dir);
  uint32_t files = 0;
  uint64_t bytes = 0;
  if (!record_copy_tree(save, copy, &files, &bytes)) {
    LOG("FAIL record: the save %s was not copied whole (%u files); the run is not recorded", save,
        files);
    return false;
  }
  LOG("record: %s, the save before the run copied (%u files, %llu bytes), %d older deleted", dir,
      files, (unsigned long long)bytes, deleted);
  return true;
}

// A stage program the draw path links from source in play (its binary was not in the cache: a
// material the list before play did not hold, or a cache the first start did not fill), one line
// each with its keys and time (fshader.h set_link_log). The vertex programs this run's draws
// loaded or linked, for vertex.keys at the run's end (PreloadList); and for fragment.keys the
// fragment program each was first drawn with (the stage load or link that follows the vertex
// program, fshader.cpp separable()).
uint64_t g_used_vertex[64], g_used_fragment[64];
uint32_t g_nused_vertex = 0, g_nused_fragment = 0;
bool g_fragment_wanted = false;
void used_vertex(uint64_t key) {
  for (uint32_t i = 0; i < g_nused_vertex; ++i)
    if (g_used_vertex[i] == key) return;
  if (g_nused_vertex < sizeof g_used_vertex / sizeof g_used_vertex[0])
    g_used_vertex[g_nused_vertex++] = key, g_fragment_wanted = true;
}
void used_fragment(uint64_t key) {
  if (!g_fragment_wanted) return;
  g_fragment_wanted = false;
  for (uint32_t i = 0; i < g_nused_fragment; ++i)
    if (g_used_fragment[i] == key) return;
  g_used_fragment[g_nused_fragment++] = key; // at most one a vertex key: 64
}

void link_in_play(const char* stage, uint64_t glsl_hash, uint64_t key, double ms) {
  LOG("shader link in play: %s glsl %016llx file %016llx.bin in %.1f ms", stage,
      (unsigned long long)glsl_hash, (unsigned long long)key, ms);
  if (strcmp(stage, "vertex") == 0) used_vertex(key);
  if (strcmp(stage, "fragment") == 0) used_fragment(key);
}

// The linked pairs this run's draws took (load_in_play, render thread), oldest first, for
// preload.keys at the run's end (PreloadList); past the array's end the oldest half is dropped.
uint64_t g_used_pairs[1024];
uint32_t g_nused_pairs = 0, g_preload_taken = 0;

// Each saved program binary a draw loads (fshader.h set_load_log), one line each with its time.
void load_in_play(const char* stage, uint64_t key, double ms, bool ok) {
  LOG("shader binary load in play: %s file %016llx.bin %s in %.1f ms", stage,
      (unsigned long long)key, ok ? "loaded" : "REFUSED", ms);
  if (ok && strcmp(stage, "vertex") == 0) used_vertex(key);
  if (ok && strcmp(stage, "fragment") == 0) used_fragment(key);
  if (!ok || strncmp(stage, "linked", 6) != 0) return;
  if (strstr(stage, "preloaded") != nullptr) ++g_preload_taken;
  constexpr uint32_t kCap = sizeof g_used_pairs / sizeof g_used_pairs[0];
  if (g_nused_pairs == kCap) {
    memmove(g_used_pairs, g_used_pairs + kCap / 2, sizeof(uint64_t) * (kCap / 2));
    g_nused_pairs = kCap / 2;
  }
  g_used_pairs[g_nused_pairs++] = key;
}

// The shader cache's preload.keys (preload_keys.h), read at the run's start and, at its end
// (play()'s return, the context current), written with the pairs the run's draws took first; the
// preloaded programs no draw took are deleted then. The same for vertex.keys (vpath), the vertex
// programs the run's draws loaded or linked first.
struct PreloadList {
  char path[1300] = ""; // "" without a shader cache: nothing read, held or written
  char vpath[1300] = "", fpath[1300] = "";
  uint64_t old[kPreloadKeys];
  uint32_t nold = 0;
  ~PreloadList() {
    if (path[0] == '\0') return;
    const uint32_t left = fshader::preload_drop();
    const bool written = preload_keys_write(path, g_used_pairs, g_nused_pairs, old, nold);
    LOG("shader preload: %u taken by draws, %u dropped untaken; %u pair loads this run, %s %s",
        g_preload_taken, left, g_nused_pairs, path, written ? "written" : "NOT written");
    if (vpath[0] == '\0') return;
    uint64_t vold[kPreloadKeys];
    const uint32_t nvold = preload_keys_read(vpath, vold, kPreloadKeys);
    const bool vwritten = preload_keys_write(vpath, g_used_vertex, g_nused_vertex, vold, nvold);
    const uint32_t nfold = preload_keys_read(fpath, vold, kPreloadKeys);
    const bool fwritten = preload_keys_write(fpath, g_used_fragment, g_nused_fragment, vold, nfold);
    LOG("shader vertex keys: %u vertex programs this run, %s %s; %u fragment programs first drawn "
        "with them, %s %s", g_nused_vertex, vpath, vwritten ? "written" : "NOT written",
        g_nused_fragment, fpath, fwritten ? "written" : "NOT written");
  }
};

// The preload's bound (core::Start::preload_reserve_mb): asked by fshader::preload before each
// pair it loads; the MemAvailable it read last, and whether it ended the preload.
uint64_t g_preload_avail_kb = 0;
bool g_preload_stopped = false;
bool preload_room_left() {
  const bool room = preload_room("/proc/meminfo", uint32_t(g_opt.preload_reserve_mb),
                                 &g_preload_avail_kb);
  g_preload_stopped = !room;
  return room;
}

// A linked pair the cache has no binary of is linked on the pair thread (pairlink.h), never by a
// draw; one line each, and one for the run at its end.
void link_off_render(uint64_t key, double ms, bool ok) {
  if (key == 0) LOG("shader pairs: FAIL the pair thread has no EGL context: pairs stay separable");
  else LOG("shader pair linked off the render thread: file %016llx.bin %s in %.1f ms",
           (unsigned long long)key, ok ? "saved" : "FAILED", ms);
}
struct PairThread {
  bool on = false;
  ~PairThread() {
    if (!on) return;
    fshader::set_pair_queue(nullptr);
    pairlink::stop();
    const pairlink::Counts n = pairlink::counts();
    LOG("shader pairs: %u queued, %u linked off the render thread (%.1f s, max %.1f s), %u "
        "failed, %u not reached by the run's end", n.queued, n.linked, n.ms_sum / 1e3,
        n.ms_max / 1e3, n.failed, n.dropped);
  }
};

// Draw-once's plans are made ahead (replay.h, session_plan_ahead, #272): the frame next()
// returned, `k` at `record`, and every frame after it that is published whole in a slot. Each
// is given once; the slots of the later ones are held until those frames are done.
void plan_ahead(Session* session, const boundary::Map& m, uint32_t k, const uint8_t* record,
                uint32_t size) {
  session_plan_ahead(session, record, size, k);
  for (uint32_t d = 1; d < boundary::kFrameSlots; ++d) {
    if (!boundary::peek(m, d, k + d, &record, &size)) return;
    session_plan_ahead(session, record, size, k + d);
  }
}

// The same for the frames published while frame `k` is replayed (replay.h, session_poll): a
// record is given as soon as the guest has published it, not only between frames, so that its
// plan is made while the frame before is drawn (#302). Unchanged part_seq: one load.
struct PlanPoll {
  Session* session;
  const boundary::Map* m;
  uint32_t k;
  const uint8_t* record;
  uint32_t size;
  uint32_t seen;  // part_seq at the last look
  static void call(void* ctx) {
    PlanPoll& p = *static_cast<PlanPoll*>(ctx);
    const uint32_t seq = boundary::load(p.m->control->part_seq);
    if (seq == p.seen) return;
    p.seen = seq;
    plan_ahead(p.session, *p.m, p.k, p.record, p.size);
  }
};

void play(Run& r, EGLDisplay display, EGLContext context, Screen* screen, GLuint program,
          GLuint vao, GpuTimer& gpu_timer, DisplayClock& clock) {
  char path[1200], guest[1200], image[1300], frames[32], save[1300], log[1200], romfs[1300];
  const bool has_romfs = g_opt.romfs[0] != '\0' || g_opt.absolute_romfs[0] != '\0' ||
                         g_opt.game_romfs[0] != '\0';
  char input[1300];
  snprintf(path, sizeof path, "%s/boundary.bin", g_opt.files);
  snprintf(guest, sizeof guest, "%s/libguest.so", g_opt.libs);
  if (g_opt.game_romfs[0] != '\0') snprintf(image, sizeof image, "%s/game/code.elf", g_opt.files);
  else if (g_opt.image[0] == '\0') snprintf(image, sizeof image, "%s/libf_boundary_draw.so", g_opt.libs);
  else snprintf(image, sizeof image, "%s/%s", g_opt.files, g_opt.image);
  if (g_opt.game_romfs[0] != '\0') snprintf(romfs, sizeof romfs, "%s", g_opt.game_romfs);
  else if (g_opt.absolute_romfs[0] != '\0')
    snprintf(romfs, sizeof romfs, "%s", g_opt.absolute_romfs);
  else
    snprintf(romfs, sizeof romfs, "%s/%s", g_opt.files, g_opt.romfs);
  snprintf(frames, sizeof frames, "%d", g_opt.frames);
  if (g_opt.shared_save[0] != '\0') snprintf(save, sizeof save, "%s", g_opt.shared_save);
  else snprintf(save, sizeof save, "%s/%s", g_opt.files, g_opt.save);
  snprintf(log, sizeof log, "%s/guest.log", g_opt.files);
  snprintf(input, sizeof input, "%s/%s", g_opt.files, g_opt.input);
  char why_dir[128];
  if (g_opt.shared_save[0] != '\0') {
    if (!shared_save_dir(save, why_dir, sizeof why_dir)) {
      LOG("FAIL save directory %s refused: %s", save, why_dir);
      return end(r, "start-up: the save folder Samus-Returns/saves cannot be used");
    }
    LOG("save directory: %s (shared storage)", save);
  } else {
    // Every directory the app owns is 0700 and the app's own (private_dir.h).
    const PrivateDir sd = private_dir(save, why_dir, sizeof why_dir);
    if (sd == PrivateDir::kRefused) {
      LOG("FAIL save directory %s refused: %s", save, why_dir);
      return end(r, "start-up: the save directory is not the app's own private directory");
    }
    if (sd == PrivateDir::kRepaired) LOG("repaired %s: %s, now 700", save, why_dir);
  }
  // Linked GL programs are kept as binaries in the app's private storage (fshader.h,
  // set_binary_dir), so a later run loads them instead of linking. A refused directory leaves the
  // cache off.
  char shaders[1200];
  snprintf(shaders, sizeof shaders, "%s/shader-cache", g_opt.files);
  const PrivateDir cd = private_dir(shaders, why_dir, sizeof why_dir);
  const bool shader_cache = cd != PrivateDir::kRefused;
  if (cd == PrivateDir::kRepaired) LOG("repaired %s: %s, now 700", shaders, why_dir);
  fshader::set_binary_dir(shader_cache ? shaders : nullptr);
  fshader::set_link_log(link_in_play);
  fshader::set_load_log(load_in_play);
  PairThread pair_thread;
  if (shader_cache && (pipeline::levers & pipeline::kLeverSeparable) == 0) {
    char why_pairs[128];
    pairlink::set_log(link_off_render);
    if (pairlink::start(display, 0, why_pairs, sizeof why_pairs)) {
      fshader::set_pair_queue(pairlink::queue);
      pair_thread.on = true;
    } else {
      LOG("shader pairs: no pair thread (%s): pairs not saved link in play", why_pairs);
    }
  }
  if (shader_cache) LOG("shader cache: %s", shaders);
  else LOG("shader cache: off (%s refused: %s)", shaders, why_dir);
  // With g_opt.preload the pairs earlier runs took are loaded here, before the guest starts, and
  // a draw takes the held program (fshader.h preload).
  PreloadList preload_list;
  g_nused_pairs = 0, g_preload_taken = 0, g_nused_vertex = 0, g_nused_fragment = 0;
  g_fragment_wanted = false;
  if (shader_cache) {
    snprintf(preload_list.path, sizeof preload_list.path, "%s/preload.keys", shaders);
    snprintf(preload_list.vpath, sizeof preload_list.vpath, "%s/vertex.keys", shaders);
    snprintf(preload_list.fpath, sizeof preload_list.fpath, "%s/fragment.keys", shaders);
    preload_list.nold = preload_keys_read(preload_list.path, preload_list.old, kPreloadKeys);
    if (g_opt.preload && !(pipeline::levers & pipeline::kLeverSeparable)) {
      const uint64_t t0 = now_ns();
      g_preload_stopped = false, g_preload_avail_kb = 0;
      const bool bounded = g_opt.preload_reserve_mb > 0;
      const uint32_t n = g_opt.preload_limit ? std::min(g_opt.preload_limit, preload_list.nold)
                                             : preload_list.nold;
      const uint32_t held = fshader::preload(preload_list.old, n, bounded ? preload_room_left : nullptr);
      LOG("shader preload: %u of %u listed pairs loaded before play in %.0f ms", held,
          preload_list.nold, double(now_ns() - t0) / 1e6);
      if (bounded) {
        uint64_t after = 0;
        preload_mem_available_kb("/proc/meminfo", &after);
        LOG("shader preload: %s the reserve of %d MB (MemAvailable %llu MB when asked last, %llu "
            "MB after)", g_preload_stopped ? "stopped by" : "within", g_opt.preload_reserve_mb,
            (unsigned long long)(g_preload_avail_kb / 1024), (unsigned long long)(after / 1024));
      }
    } else {
      LOG("shader preload: off (%u pairs listed)", preload_list.nold);
    }
  }
  // The savestates live in <states>/<name>/ (boundary.h, "Savestates"); a directory that is
  // refused leaves every save and load refused by name, the run goes on.
  snprintf(r.states, sizeof r.states, "%s", g_opt.states);
  if (g_opt.shared_save[0] != '\0') {
    if (!shared_save_dir_at(r.states, why_dir, sizeof why_dir)) {
      LOG("FAIL states directory %s refused: %s; every save and load is refused", r.states, why_dir);
      r.states[0] = '\0';
    } else {
      LOG("states directory: %s (shared storage)", r.states);
    }
  } else {
    const PrivateDir sts = private_dir(r.states, why_dir, sizeof why_dir);
    if (sts == PrivateDir::kRepaired) LOG("repaired %s: %s, now 700", r.states, why_dir);
    if (sts == PrivateDir::kRefused) {
      LOG("FAIL states directory %s refused: %s; every save and load is refused", r.states, why_dir);
      r.states[0] = '\0';
    }
  }
  // A run from a state (--es state, or a load the guest took: run) has its session from the
  // state's renderer.bin first: its frame is the boundary's first (create's first_frame).
  Session*& session = r.session;
  if (r.from[0] != '\0') {
    char bin[1400];
    snprintf(bin, sizeof bin, "%s/renderer.bin", r.from);
    session = session_open_state(bin, &r.first);
    if (session == nullptr) {
      note("load refused: %s: %s", r.from, session_line(nullptr));
      return end(r, "start-up: the state's renderer part could not be loaded");
    }
    r.k = r.first;
    LOG("state: the session starts from %s at frame %u", bin, r.first);
  }
  if (g_opt.audio_hw < 1 || g_opt.audio_hw > int(boundary::kAudioRingFrames)) {
    LOG("FAIL audiohw %d: the high-water mark is 1-%u audio frames", g_opt.audio_hw,
        boundary::kAudioRingFrames);
    return end(r, "start-up: the audiohw extra is out of range");
  }
  if (g_opt.skip != kSkipNewest && g_opt.skip != kSkipChanged) {
    LOG("FAIL skip %d: the rules are 0 and 4", g_opt.skip);
    return end(r, "start-up: the skip extra is out of range");
  }
  // The stream first, so that the boundary says the app reads the ring only when a stream exists to
  // read it (audio_consumer; without it the guest neither writes nor waits).
  audio::set_stretch(g_opt.stretch != 0);
  r.sink = g_opt.audio != 0 && audio::open();
  bool& sound = r.sound;
  sound = r.sink;
  boundary::Map& m = r.m;
  const char* why;
  if (!boundary::create(path, uint32_t(g_opt.wait_ms), &m, &why, sound, uint32_t(g_opt.audio_hw),
                        r.first)) {
    LOG("FAIL boundary: %s", why);
    m.control = nullptr; // create may fail after the mapping: the run has no control page
    return end(r, "start-up: the boundary file could not be made");
  }
  if (sound && !audio::start(&m)) {
    m.control->audio_consumer = 0; // before the guest starts: it never waits on a silent stream
    sound = false;
  }
  LOG("audio %s, high-water %d frames, stretch %s", sound ? "on" : "off", g_opt.audio_hw,
      g_opt.stretch != 0 ? "on" : "off");
  LOG("present: skip rule %d (%s)", g_opt.skip, kSkipName[g_opt.skip]);
  input_attach(m.control); // the UI thread's input goes into the block from now on
  if (r.from[0] == '\0') { // (a run from a state has its session already)
    if (strcmp(g_opt.fault, "session") == 0) LOG("FAULT session: session_open() is not called");
    else session = session_open();
  }
  if (session == nullptr) {
    LOG("FAIL out of memory");
    return end(r, "start-up: no replay session");
  }
  session_plan_thread(session);
  // The mode follows the build: the player's build leaves out a draw that would stop and plays
  // on (tell_left_out); the developer build keeps the hard STOP. A guest's STOP stays hard in
  // both.
#ifdef MSR_PLAYER_MODE
  session_leave_out_draws(session);
  LOG("player mode: a draw the renderer cannot make is left out, the game plays on (a guest STOP still ends the run)");
#else
  LOG("developer mode: a renderer STOP ends the run");
#endif
  if (g_opt.pica_stop_frame > 0) {
    session_force_draw_stop(session, uint32_t(g_opt.pica_stop_frame));
    LOG("pica: the first draw at or after frame %d stops (the intent's pica_stop_frame)",
        g_opt.pica_stop_frame);
  }
  // An owner's play (no input script) is recorded (record_begin). Its log is the recording's
  // guest.log, and <files>/guest.log a symlink to it; any other run writes <files>/guest.log
  // itself, made anew (a symlink of an earlier run is removed, never followed). The core reads
  // the guest's log by its own path (r.guest_log), never through the symlink: on a filesystem
  // where symlink() fails the link is missing and only the line below says so; the run, its
  // title line and its end log hold.
  char rec[1300], rec_input[1400], rec_log[1400];
  // A run from a state is not recorded (the guest refuses it: a recording replays from the start).
  if (g_opt.input[0] == '\0' && r.from[0] != '\0')
    LOG("record: none, a run from a state is not recorded");
  const bool recorded =
      g_opt.input[0] == '\0' && r.from[0] == '\0' && record_begin(save, rec, sizeof rec);
  unlink(log);
  snprintf(r.guest_log, sizeof r.guest_log, "%s", log);
  if (recorded) {
    snprintf(rec_input, sizeof rec_input, "%s/play.input", rec);
    snprintf(rec_log, sizeof rec_log, "%s/guest.log", rec);
    snprintf(r.guest_log, sizeof r.guest_log, "%s", rec_log);
    char target[1400];
    snprintf(target, sizeof target, "%s", rec + strlen(g_opt.files) + 1); // recordings/<name>
    strncat(target, "/guest.log", sizeof target - strlen(target) - 1);
    if (symlink(target, log) != 0)
      LOG("record: no link %s -> %s (%s); the guest's log is %s", log, target, strerror(errno),
          rec_log);
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 1, recorded ? rec_log : log,
                                   O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
  posix_spawn_file_actions_adddup2(&actions, 1, 2);
  char* argv[] = {guest, image, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  int argc = 2;
  // The guest's --frames takes 1 to 999999999 and, without it, runs until it is ended
  // (runtime/guest/main.cpp): a run with frames 0 or less has no frame limit, so --frames is left
  // out.
  if (g_opt.frames > 0) {
    argv[argc++] = const_cast<char*>("--frames");
    argv[argc++] = frames;
  }
  argv[argc++] = const_cast<char*>("--save-dir");
  argv[argc++] = save;
  // The guest stops at the point --frames N would end it (runtime/guest/main.cpp); a value above
  // its 999999999 is refused there (exit 2, its log says why).
  char stop_frame[16];
  if (g_opt.stop_frame > 0) {
    snprintf(stop_frame, sizeof stop_frame, "%d", g_opt.stop_frame);
    argv[argc++] = const_cast<char*>("--stop-at-frame");
    argv[argc++] = stop_frame;
    LOG("guest: --stop-at-frame %d (the intent's stop_frame): a STOP is forced there", g_opt.stop_frame);
  }
  argv[argc++] = const_cast<char*>("--boundary");
  argv[argc++] = path;
  char lever[16];
  // The renderer's bits (pipeline::kRendererLevers) are kept here; the other bits are the
  // guest's, which refuses a bit no lever has and the levers this port does not implement, by
  // name (exit 2, its log says why).
  if (const unsigned guest_levers = unsigned(g_opt.lever) & ~pipeline::kRendererLevers; guest_levers != 0) {
    snprintf(lever, sizeof lever, "%u", guest_levers);
    argv[argc++] = const_cast<char*>("--lever");
    argv[argc++] = lever;
  }
  if (profile_has(core::kProfileOffGuest)) { // the guest's stages, every 100 frames, into guest.log
    argv[argc++] = const_cast<char*>("--measure");
    argv[argc++] = const_cast<char*>("100");
  }
  // The player's language, which the guest's cfg:u answers when the game has it
  // (runtime/guest/title.cpp). The in-game menu's choice (menu.h, settings.txt) wins; with Auto
  // it is the platform's. Passed only as the guest accepts it (2 to 8 letters a-z); anything
  // else is named here and left out: the game's default.
  const char* language = menu::language_code(g_menu.set.language);
  if (language[0] != '\0') LOG("guest: language %s, the menu's choice", language);
  else language = g_opt.language;
  bool language_ok = strlen(language) >= 2 && strlen(language) <= 8;
  for (const char* p = language; *p != '\0'; ++p) language_ok = language_ok && *p >= 'a' && *p <= 'z';
  if (language_ok) {
    argv[argc++] = const_cast<char*>("--language");
    argv[argc++] = const_cast<char*>(language);
  } else if (language[0] != '\0') {
    LOG("guest: language '%s' is not 2 to 8 letters a-z: not passed (the game's default)", language);
  }
  if (has_romfs) { // without a container: the synthetic program's run
    argv[argc++] = const_cast<char*>("--romfs");
    argv[argc++] = romfs;
  }
  // A script of presses (*.input in `files`). With it the guest reads
  // no input from the app: the script wins (runtime/hle/ipc_hid.cpp, hid_input_frame), so the run
  // is the host's run of the same script.
  if (g_opt.input[0] != '\0') {
    argv[argc++] = const_cast<char*>("--input-script");
    argv[argc++] = input;
  }
  if (recorded) { // what HID takes from this app, as a script
    argv[argc++] = const_cast<char*>("--record-input");
    argv[argc++] = rec_input;
  }
  // A load on the device leaves the player's own saves alone - the guest loads with this run's
  // --save-dir as it is (--state-saves live), never the state's copy of them.
  if (r.from[0] != '\0') {
    argv[argc++] = const_cast<char*>("--state-load");
    argv[argc++] = r.from;
    argv[argc++] = const_cast<char*>("--state-saves");
    argv[argc++] = const_cast<char*>("live");
  }
// a run ended during its start (stop or a takeover during the depth check)
// starts no guest only to ask it to stop and kill it.
  if (g_quit) {
    posix_spawn_file_actions_destroy(&actions);
    LOG("the run ended before its guest was started");
    return end(r, g_quit_why.load());
  }
  pid_t& child = r.child;
  run_nice(r, true); // before the spawn, so that the guest inherits it
  run_cores(r, true); // lever (ii)
  int sp = EAGAIN;
  if (strcmp(g_opt.fault, "spawn") == 0)
    LOG("FAULT spawn: posix_spawn() is not called, it fails as EAGAIN");
  else
    sp = posix_spawn(&child, guest, &actions, nullptr, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  if (sp == 0) guest_cores(r); // lever (ii)
  if (sp == 0 && r.run_nice_set) { // the guest's main thread, explicitly
    const int g = setpriority(PRIO_PROCESS, id_t(child), kRunNice) == 0 ? 0 : errno;
    LOG("PLACE nice %d for the render thread (was %d) and the guest's main thread%s%s", kRunNice,
        r.run_nice_before, g != 0 ? ", failed for the guest: " : "", g != 0 ? strerror(g) : "");
  }
  LOG("guest started: %s pid %d (spawn %d), image %s, romfs %s, save %s, frames %s, wait %d ms, "
      "swap interval %d, input %s, record %s, lever %d, render tid %d, state %s", guest,
      int(child), sp, image, has_romfs ? romfs : "none", save,
      g_opt.frames > 0 ? frames : "no limit", g_opt.wait_ms, g_opt.interval,
      g_opt.input[0] ? input : "none", recorded ? rec_input : "none", g_opt.lever, int(gettid()),
      r.from[0] ? r.from : "none");
  if (sp != 0) {
    child = -1;
    LOG("FAIL the guest could not be started: posix_spawn %d (%s)", sp, strerror(sp));
    return end(r, "start-up: the guest could not be started");
  }

// --- the frames --------------------------------------------------------------------------
  boundary::Control& c = *m.control;
  const size_t max_times = 1u << 20;
  uint64_t* times = static_cast<uint64_t*>(malloc(max_times * sizeof(uint64_t)));
// The work of a frame without the display: from the slot found to the slot freed (the replay
// through runtime/pica and the GL calls it queues, not their completion on the GPU).
  uint64_t* work = static_cast<uint64_t*>(malloc(max_times * sizeof(uint64_t)));
  size_t ntimes = 0, nwork = 0;
#ifdef MSR_VULKAN
  uint32_t traced = 0;  // the frames of the measured window, for the pass table
#endif
  // The measured frames' app stages (ns): the wait for the frame, the screens' textures, the
  // present before the swaps, the swaps; the replay's own are profile::ns.
  uint64_t app_wait = 0, app_shown = 0, app_present = 0, app_swap = 0;
  Causes causes; // with profile 1 or 2
  Window window; // with profile 1 or 2
  Sched sched; // with profile 1 or 2
  LateAcc acc; // the sums for the LATE lines (measured runs)
  PresentCount pcount; // the present's parts (measured runs)
  audio::Counts audio_at_window; // the sink's counts at the window's first frame
  uint64_t audio_window_from = 0;
  bool counting = false;
  uint64_t last_present = 0;
  uint64_t first = 0, measure_from = 0, measure_to = 0;
  bool stopping = false;
  bool &ok = r.ok, &exited = r.exited;
  int& code = r.code;
  uint32_t& k = r.k;
  uint32_t measured_from_k = 0; // frames read; the one shown first in the measure window
  // A guest that stops publishing frames reads neither app_request
// nor the app's lock, so it would live on until --frames. The app measures how long it has
// waited for the next frame; past quiet_ms the run ends and finish ends the guest (asked,
// then killed). 0 while no wait is going on.
  uint64_t waiting_since = 0;
// an AUDIO line every 10 s from the guest's start, with the rate over those 10 s.
  const uint64_t audio_from = now_ns();
  uint64_t audio_next = audio_from + 10000000000ull;
  uint32_t audio_read_before = 0;
  // The measurement's lines, at the window's end - or at the run's end when that comes first
  // (`partial`): the route ended inside the window, and the part of it measured is reported all
  // the same, said so by a line before.
  auto report = [&](bool partial) {
    clock.late_on = false; // the LATE lines are the window's, as the counts below
    if (g_opt.profile != 0) window.log(now_ns(), measure_from, k, sound, clock); // its last part
    const double part_s = double(now_ns() - measure_from) / 1e9;
    if (partial)
      LOG("MEASURE window ended early: the run ended %.1f s into the %d s window; the MEASURE "
          "lines cover that part", part_s, g_opt.measure_s);
    if (ntimes < 2 || nwork == 0) {
      LOG("MEASURE window: fewer than two frames shown in it, no numbers");
      return;
    }
    const int seconds = partial ? int(part_s) : g_opt.measure_s;
// The measurement: intervals between frames shown, sorted.
    const size_t n = ntimes - 1;
    // The mean rate: frames shown per second from the first measured frame to the last, since
    // the intervals' p50 falls on either of two modes.
    const double mean_fps = double(n) * 1e9 / double(times[n] - times[0]);
    for (size_t i = 0; i < n; ++i) times[i] = times[i + 1] - times[i];
    qsort(times, n, sizeof(uint64_t), compare_u64);
    const double p50 = double(times[n / 2]) / 1e6, p95 = double(times[n * 95 / 100]) / 1e6;
    LOG("MEASURE interval %d: %zu frames in %d s after %d s warm-up; frame time p50 %.3f ms "
        "p95 %.3f ms max %.3f ms; fps p50 %.2f p95 %.2f mean %.2f; RSS app %ld kB guest %ld kB",
        g_opt.interval, n, seconds, g_opt.warmup_s, p50, p95,
        double(times[n - 1]) / 1e6, 1000.0 / p50, 1000.0 / p95, mean_fps, rss_kb(getpid()),
        rss_kb(child));
    LOG("MEASURE guest frames %u-%u read in the window (guest.log: guest: MEASURE lines)",
        measured_from_k, k - 1);
    qsort(work, nwork, sizeof(uint64_t), compare_u64);
    LOG("MEASURE frame work without the display (%zu frames): p50 %.3f ms p95 %.3f ms max %.3f ms",
        nwork, double(work[nwork / 2]) / 1e6, double(work[nwork * 95 / 100]) / 1e6,
        double(work[nwork - 1]) / 1e6);
    if (g_opt.profile != 0 && nwork > 0) {
// Mean per measured frame, ms, over the frames from the first measured one to this one.
      const double f = 1e6 * double(nwork);
      const uint64_t* p = profile::ns;
      LOG("MEASURE stages, profile %d, mean ms per frame over %zu frames: wait %.3f | replay: "
          "parse %.3f draw %.3f (arrays %.3f config %.3f gl %.3f rest %.3f, %.1f draws) flush "
          "%.3f load %.3f gpu-wait %.3f read-colour %.3f "
          "detile-colour %.3f depth-pass %.3f detile-depth %.3f transfer %.3f | screens %.3f "
          "present %.3f swap %.3f",
          g_opt.profile, nwork, double(app_wait) / f, double(p[profile::kParse]) / f,
          double(p[profile::kDraw] + p[profile::kDrawArrays] + p[profile::kDrawConfig] +
                 p[profile::kDrawGl]) / f,
          double(p[profile::kDrawArrays]) / f, double(p[profile::kDrawConfig]) / f,
          double(p[profile::kDrawGl]) / f, double(p[profile::kDraw]) / f,
          double(profile::count[profile::kDraw]) * 1e6 / f, double(p[profile::kFlush]) / f,
          double(p[profile::kLoad]) / f, double(p[profile::kGpuWait]) / f,
          double(p[profile::kReadColour]) / f, double(p[profile::kDetileColour]) / f,
          double(p[profile::kDepthPass]) / f, double(p[profile::kDetileDepth]) / f,
          double(p[profile::kTransfer]) / f, double(app_shown) / f, double(app_present) / f,
          double(app_swap) / f);
      char loads_line[512];
      profile::format_loads(loads_line, sizeof loads_line);
      LOG("MEASURE %s", loads_line);
      LOG("MEASURE fill bytes saved: scan %llu copy %llu",
          (unsigned long long)profile::fill_scan_bytes_saved,
          (unsigned long long)profile::fill_copy_bytes_saved);
      char overlaps_line[1024];
      profile::format_overlaps(overlaps_line, sizeof overlaps_line);
      LOG("MEASURE %s", overlaps_line);
      for (int i = 0; i < profile::kTallies; ++i) {
        // A log line is cut at about 4 kB (logcat); the keys are few.
        char line[4000];
        profile::format_tally(line, sizeof line, static_cast<profile::Tally>(i));
        LOG("MEASURE %s over %zu frames", line, nwork);
      }
    }
    if (g_opt.profile != 0) {
      char changed[1024]; // per draw what changed since the draw before (profile.h)
      profile::format_changes(changed, sizeof changed);
      LOG("MEASURE draws: %s", changed);
      causes.log();
// The present's parts (PresentCount): ms a present, wall/CPU, per screen; one line.
      char parts[2][300];
      for (int i = 0; i < 2; ++i) {
        const PresentCount::Screen& c = pcount.screen[i];
        const double n = c.presents > 0 ? 1e6 * double(c.presents) : 1.0;
        snprintf(parts[i], sizeof parts[i], "%s presents %llu same %llu, ms a present wall/cpu: "
                 "dequeue %.3f/%.3f blit %.3f/%.3f swap %.3f/%.3f other %.3f/%.3f",
                 i == 0 ? "top" : "bottom", (unsigned long long)c.presents,
                 (unsigned long long)c.same, double(c.wall[0]) / n, double(c.cpu[0]) / n,
                 double(c.wall[1]) / n, double(c.cpu[1]) / n, double(c.wall[2]) / n,
                 double(c.cpu[2]) / n, double(c.wall[3]) / n, double(c.cpu[3]) / n);
      }
      const double fr = pcount.frames > 0 ? 1e6 * double(pcount.frames) : 1.0;
      LOG("MEASURE present: frames %llu; %s; %s; release a frame wall/cpu %.3f/%.3f ms",
          (unsigned long long)pcount.frames, parts[0], parts[1], double(pcount.release_wall) / fr,
          double(pcount.release_cpu) / fr);
      const uint64_t* q = causes.pictures;
      LOG("MEASURE pictures: %llu intervals between presents of a new picture; in refreshes: "
          "1: %llu, 2: %llu, 3: %llu, 4+: %llu",
          (unsigned long long)(q[1] + q[2] + q[3] + q[4]), (unsigned long long)q[1],
          (unsigned long long)q[2], (unsigned long long)q[3], (unsigned long long)q[4]);
      clock.log();
    }
    if (sound && audio_window_from != 0) {
      const audio::Counts a = audio::counts();
      const double s = double(now_ns() - audio_window_from) / 1e9;
      const double out = s * double(a.rate);
      const cbtime::Stats cb = window.all(sound);
      LOG("MEASURE audio over the window (%.1f s): read %u frames, %.2f a second (204.55 is real "
          "time), underruns %u, silence %llu of %.0f output frames at %d Hz (%.2f %%), xruns %d; "
          "the data callback: p50 %u us, p95 %u us, max %u us over %u callbacks; stretch %s: ratio "
          "%.3f, delay %.1f ms, %u jumps, %u holds",
          s, a.read - audio_at_window.read, double(a.read - audio_at_window.read) / s,
          a.underruns - audio_at_window.underruns,
          (unsigned long long)(a.silent - audio_at_window.silent), out, a.rate,
          out > 0 ? 100.0 * double(a.silent - audio_at_window.silent) / out : 0.0, a.xruns, cb.p50,
          cb.p95, window.cb_max_all, cb.count, g_opt.stretch != 0 ? "on" : "off",
          audio_ratio(audio_at_window, a), audio_delay_ms(audio_at_window, a),
          a.jumps - audio_at_window.jumps, a.holds - audio_at_window.holds);
    }
    if (gpu_timer.usable) {
      gpu_timer.poll(true);
      LOG("MEASURE gpu (timer queries) replay per queried frame: mean %.3f ms over %u frames, "
          "%u dropped as disjoint, %u not queried (ring full)",
          gpu_timer.frames > 0 ? double(gpu_timer.sum_ns) / 1e6 / gpu_timer.frames : 0.0,
          gpu_timer.frames, gpu_timer.disjoint, gpu_timer.skipped);
    }
  };
  while (!g_quit) {
    // Paused (the app has left the screen) the thread waits here; the quiet time is
    // CLOCK_MONOTONIC, which also runs while the app is paused or frozen, so a wait for a frame
    // that began before the pause starts again after it.
// Rule 4: back from a pause the surfaces are new, so the next frame is shown whatever it holds.
// The in-game menu holds the run the same way, on the surfaces it has (menu_hold).
    uint32_t menu_state = 0;
    if (park(r, sound, c) ||
        menu_hold(r, sound, c, display, context, screen, program, vao, clock, &menu_state)) {
      if (menu_state != 0) g_state_want.store(menu_state);
      waiting_since = 0, r.must_show = true;
      if (sound && !g_quit) { // the ring is filled before the stream starts
        r.wake = kWakeFill, r.resumed_ns = now_ns(), r.wake_streak = 0;
        r.wake_from = audio::counts(), r.wake_underruns = r.wake_from.underruns;
        r.wake_shown = r.wake_skipped = r.wake_held = 0, r.wake_counted = false;
        boundary::store(c.audio_high_water, boundary::kAudioRingFrames);
        wake_nice(r, true);
      }
    }
    if (g_quit) break;
    wake_step(r, c);
    title_step(r);
    state_step(r, c); // the player's savestate requests and their answers
    if (!r.wake_counted && now_ns() - r.resumed_ns >= 3000000000ull) {
      r.wake_counted = true;
      wake_nice(r, false);
      const audio::Counts a = audio::counts();
      LOG("AUDIO after the pause: in the 3 s after the resume %u pictures presented, %u left out "
          "for the sound, %u while a display held its pictures; underruns %u (%llu frames of "
          "silence)", r.wake_shown, r.wake_skipped, r.wake_held,
          a.underruns - r.wake_from.underruns, (unsigned long long)(a.silent - r.wake_from.silent));
    }
    if (sound && now_ns() >= audio_next) {
      const audio::Counts a = audio::counts();
      LOG("AUDIO at %llu s: read %u (%.2f a second over the last 10 s), underruns %u (%llu frames "
          "of silence), xruns %d, guest audio timeouts %u dropped %u; frame queue timeouts guest "
          "%u app %u",
          (unsigned long long)((audio_next - audio_from) / 1000000000ull), a.read,
          double(a.read - audio_read_before) / 10.0, a.underruns, (unsigned long long)a.silent,
          a.xruns, boundary::load(c.audio_timeouts), boundary::load(c.audio_dropped),
          boundary::load(c.guest_timeouts), boundary::load(c.app_timeouts));
      audio_read_before = a.read;
      audio_next += 10000000000ull;
    }
    const uint8_t* record;
    uint32_t size;
    bool bad;
    ledger::render().enter(ledger::kWait);
    const uint64_t wait0 = now_ns();
    if (waiting_since == 0) waiting_since = wait0;
    const boundary::Next got = boundary::next(m, k, &record, &size, &bad, &why);
    ledger::render().enter(ledger::kLoop);
    if (got == boundary::Next::kTimeout) {
      wake_step(r, c);
      int status;
      if (waitpid(child, &status, WNOHANG) == child) {
        exited = true;
        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        LOG("FAIL the guest ended without a word, exit %d", code);
        end(r, "the guest exited without a word");
        break;
      }
      const uint64_t quiet = now_ns() - waiting_since;
      if (g_opt.quiet_ms > 0 && quiet >= uint64_t(g_opt.quiet_ms) * 1000000ull) {
        LOG("FAIL the guest has published no frame for %llu ms (after frame %u; quiet %d ms): "
            "it is ended", (unsigned long long)(quiet / 1000000ull), k, g_opt.quiet_ms);
        end(r, "the guest went quiet");
        break;
      }
      continue;
    }
    if (got == boundary::Next::kAsk) {
      // The guest asks for the renderer's part of a savestate (boundary.h, "Savestates"): it has
      // published every frame before the state's and waits; the session has replayed them all
      // (next() asks only when no frame waits), so it is exactly at the state's frame - unless a
      // frame was lost, which the frame check refuses. renderer.bin goes into the guest's
      // <dir>.tmp, which the guest then puts in place (replay.h, session_save).
      uint32_t frame = 0;
      char dir[boundary::kStatePathBytes], bin[boundary::kStatePathBytes + 16];
      const uint32_t count = boundary::renderer_asked(c, &frame, dir);
      // next() reads renderer_ask after frame_seq, so an ask may show before the last frame
      // published ahead of it: a state ahead of the session is not answered yet - the next turn
      // reads the frames before it, then sees the ask again.
      if (frame > k) continue;
      snprintf(bin, sizeof bin, "%s/renderer.bin", dir);
      r.ask_frame = frame;
      r.ask_why[0] = '\0';
      if (frame != k)
        snprintf(r.ask_why, sizeof r.ask_why, "the renderer is at frame %u, not the state's %u", k,
                 frame);
      else if (!session_save(session, bin))
        snprintf(r.ask_why, sizeof r.ask_why, "the renderer's part: %s", session_line(session));
      LOG("state: the renderer's part for frame %u %s%s", frame,
          r.ask_why[0] ? "not written: " : "written", r.ask_why);
      boundary::renderer_answer(m, count, r.ask_why[0] == '\0');
      continue;
    }
    if (got == boundary::Next::kStopped) {
      if (bad) {
        LOG("FAIL frame %u: %s", k, why);
        boundary::request_stop(m); // the guest must not wait for ever on a ring nobody reads
        end(r, "a frame broke the frame queue's protocol");
      } else if (r.state_req != 0 && (r.state_req & 0xFF) == boundary::kStateLoad &&
                 boundary::load(c.guest_state) ==
                     ((r.state_req & ~0xFFu) | boundary::kStateLoading)) {
        // The guest took the player's load and ended (exit 7, "guest: END the app asked for a
        // load"): run() starts the next run from the state, a new guest, boundary and session.
        snprintf(r.load_next, sizeof r.load_next, "%s", r.state_dir);
        snprintf(r.ended, sizeof r.ended, "the player loaded the state %.64s",
                 strrchr(r.state_dir, '/') + 1);
      } else if (r.ended[0] == '\0') {
        snprintf(r.ended, sizeof r.ended, "the guest ended");
      }
      break;
    }
    const uint64_t w0 = now_ns();
    window.got(k, boundary::published_ns(m, k));
    if (k == r.first) r.first_wait_ns = w0 - waiting_since;
    else if (w0 - waiting_since > r.longest_wait_ns) r.longest_wait_ns = w0 - waiting_since;
    waiting_since = 0;
    if (!stopping && measure_from != 0 && w0 >= measure_from && !counting) {
      counting = true; // the first measured frame: the stages count from here
      profile::reset();
      gpu_timer.poll(true);
      gpu_timer.reset();
      clock.reset();
      app_wait = app_shown = app_present = app_swap = 0;
      pcount = PresentCount();
      causes = Causes();
      causes.take();
      if (sound) audio_at_window = audio::counts(), audio_window_from = w0;
      window.start_all(sound);
      window.begin(w0, k, sound, clock);
      ledger::render().take(); // the ledger's first second starts with the window
      blocked::reset();
      if (profile_has(core::kProfileOffLate)) { // the LATE lines from here, measured runs only
        acc = LateAcc();
        sched.start(child);
        clock.sched_ok = sched.usable, clock.threads = sched.n;
        clock.origin = w0, clock.late_on = true;
// the LATE lines' "at <s>" are seconds from this time; logged as CLOCK_MONOTONIC
// nanoseconds (now_ns) so that a system-wide trace on the same clock (ftrace trace_clock
// "mono") can be lined up with each late picture.
        LOG("LATE: window origin %llu ns CLOCK_MONOTONIC", (unsigned long long)w0);
      }
    }
    const bool counted = counting && !stopping;
    if (counted && g_opt.profile != 0 && w0 >= window.next) {
      ledger::Scope part(&ledger::render(), ledger::kLog);
      window.log(w0, measure_from, k, sound, clock);
      window.begin(w0, k, sound, clock);
      sched.scan(), clock.threads = sched.n; // threads the guest started since
    }
    if (counted) app_wait += w0 - wait0, causes.wait += w0 - wait0, window.wait += w0 - wait0;
#ifdef MSR_VULKAN
    // --ei profile 3: profile 1, and the GPU's passes of 60 frames as a table
    // (runtime/vkgl/trace.h).
    // Frames 5000-5059: the same pictures in every run from the quick savestate.
    if (g_opt.profile == 3 && k >= 5000 && traced < 2) {
      if (traced == 0) vkgl::trace_passes(60), traced = 1;
      else vkgl::trace_frame(), traced = k >= 5060 ? 2 : 1;
    }
#endif
    if (counted) gpu_timer.start();
// this frame's publish time (boundary.h), and the replay's stages for the LATE lines.
    const uint64_t pub = boundary::published_ns(m, k);
    const bool late_on = counted && profile_has(core::kProfileOffLate);
    uint64_t st[profile::kStages] = {};
    const uint64_t q0 = profile::query_count, qns0 = profile::query_ns;
    if (late_on) memcpy(st, profile::ns, sizeof st);
    ledger::render().enter(ledger::kReplay);
    int rc;
    {
      const blocked::Section section;  // --ei profile 4: what the replay waits for (#302)
      // What is published after this load is given by the poll or below.
      PlanPoll poll = {session, &m, k, record, size, boundary::load(c.part_seq)};
      plan_ahead(session, m, k, record, size);
      session_poll(session, &PlanPoll::call, &poll);
      rc = session_frame(session, record, size, k, nullptr);
      session_poll(session, nullptr, nullptr);
      // Frames published after the last look: planned while this one is presented. The frame
      // itself is taken already, so only those after it are given.
      if (rc == 0) plan_ahead(session, m, k, record, size);
    }
    ledger::render().enter(ledger::kLoop);
    gpu_timer.stop();
    if (late_on) {
      uint64_t d[profile::kStages];
      for (int i = 0; i < profile::kStages; ++i) d[i] = profile::ns[i] - st[i];
      const uint64_t draw = d[profile::kDraw] + d[profile::kDrawArrays] +
                            d[profile::kDrawConfig] + d[profile::kDrawGl];
      uint64_t all = 0;
      for (int i = 0; i < profile::kStages; ++i) all += d[i];
      acc.parse += d[profile::kParse], acc.draw += draw, acc.rest += all - draw - d[profile::kParse];
      acc.queries += profile::query_count - q0, acc.query_ns += profile::query_ns - qns0;
    }
    boundary::done(m, k);
    if (!stopping && measure_from != 0 && w0 >= measure_from && nwork < max_times)
      work[nwork++] = now_ns() - w0;
    if (rc != 0) {
      LOG("%s%s", rc == 2 ? "FAIL " : "", session_line(session));
      snprintf(r.stop, sizeof r.stop, "%s%s", rc == 2 ? "FAIL " : "", session_line(session));
      end(r, "a frame did not replay");
      boundary::request_stop(m);
      break;
    }
#ifdef MSR_PLAYER_MODE
    if (session_left_out_kinds(session) != r.kinds_told) tell_left_out(r);
#endif
    ++k;
// Until a DisplayTransfer has loaded both screens nothing is shown (the game's first frames).
    uint32_t rows[2];
    if (!session_screen_loaded(session, 0) || !session_screen_loaded(session, 1)) continue;
    // The frame queue blocks the guest: frame records are deltas and every one must be replayed,
    // so when the app falls behind real time it catches up by not presenting a frame whose
    // successor is already published - the newest ready frame is the one shown. The
    // skip rule limits how many go unshown in a row (skip_present), so a replay that stays slower
    // than real time does not freeze the picture: rule 0 still shows every fourth frame, rule 4
    // every second new picture.
    // A transfer can reload the same framebuffers without touching either picture.
    // Count possible changes on both screens, including writes to a displayed buffer.
    // A changed picture may be presented one record later under backlog. Pair the
    // transfers by source frame even when the presents themselves are one or three apart.
    const uint32_t top = session_screen_changes_of(session, 0);
    if (top != r.top_seen) r.top_seen = top, r.top_frame = k - 1;
    const uint32_t changes = g_opt.skip == kSkipChanged
                                 ? top + session_screen_changes_of(session, 1)
                                 : session_screen_changes(session);
    const bool changed = r.must_show || changes != r.changes_shown;
    // Frame k - 1 (the one just replayed) holds a new picture of the game's when the screens
    // changed in it, shown or not; its gap counts from the one before (ontime.h). A frame shown
    // without a change of its own (the first on new surfaces) counts from the last.
    clock.frame = k - 1, clock.gap = (k - 1) - r.game_frame;
    clock.recv = w0, clock.pub = pub;
    if (changes != r.changes_seen) r.game_frame = k - 1, r.changes_seen = changes;
    const uint32_t newer = boundary::load(c.frame_seq) - k;
    if (wake_skip_present(r.wake, boundary::load(c.audio_written) - boundary::load(c.audio_read),
                          uint32_t(g_opt.audio_hw), newer, r.must_show)) {
      ++r.wake_skipped; // the guard, audio first
      continue;
    }
    // A long replay can already have spent several refreshes on this picture. Skipping
    // it then adds the cost of the next replay to the same visible stall (RG DS, #352).
    const bool overdue = last_present && now_ns() - last_present >= 3 * DisplayClock::kRefresh;
    if (skip_present(g_opt.skip, newer, r.skipped_in_row, changed, overdue)) {
      if (g_opt.skip == kSkipChanged && !changed) ++r.unchanged; // its picture is shown already
      else ++r.skipped, ++r.skipped_in_row;
      continue;
    }
    // In the 3 s after a resume (until the 3 s line, not only while the sound's phases run: they
    // may end before the display takes pictures again) a present never waits for a display that
    // holds its pictures back (DisplayClock::backed_up); the frame is replayed and not shown, and
    // the next one tries again. Not the first frame on new surfaces (no frame of theirs is
    // pending yet anyway).
    if (!r.wake_counted && !r.must_show) {
      bool held = false;
      {
        std::lock_guard<std::mutex> l(g_present_mu);
        for (int i = 0; i < 2 && !g_paused; ++i) held |= clock.backed_up(i, display, g_surface[i]);
      }
      if (held) {
        ++r.wake_held;
        continue;
      }
    }
    r.skipped_in_row = 0;
    const bool fresh = r.must_show; // the first present on new surfaces
    r.changes_shown = changes, r.must_show = false;
    if (!r.wake_counted) ++r.wake_shown;
    uint64_t swap = 0, buffer = 0;
    bool shown = true, presented = false;
    // The presents that add a picture to the display's count (and so may be late).
    const bool picture =
        ((counted && g_opt.profile != 0) || g_counter.load(std::memory_order_relaxed)) && changed;
    {
      ledger::Scope part(&ledger::render(), ledger::kPresent);
      // The surfaces only under the lock, and current only inside it; paused (a pause between the
      // loop's top and here), the frame is replayed but not shown.
      std::lock_guard<std::mutex> l(g_present_mu);
      const uint64_t p_all = now_ns();
      for (int i = 0; i < 2 && shown && !g_paused; ++i) {
// The screen shows the picture its last present on this surface showed.
        const uint32_t of = session_screen_changes_of(session, i);
        const bool same = !fresh && of == r.shown_of[i] && screen[i].made == g_surfaces_made;
        PresentCount::Screen* pc = late_on ? &pcount.screen[i] : nullptr;
        if (pc != nullptr && same) ++pc->same;
        const uint64_t p0 = now_ns();
        uint32_t tex_w = 0, tex_h = 0;
        GLuint image;
        {
          ledger::Scope tex(&ledger::render(), ledger::kTexture);
          image = session_screen_texture(session, i, &rows[i], &tex_w, &tex_h);
        }
        const uint64_t p1 = now_ns();
        if (image == 0) {
          LOG("FAIL %s", session_line(session));
          shown = false;
          continue;
        }
        const uint32_t guest_frame = clock.frame, guest_gap = clock.gap;
        if (i == 0 && g_opt.interpolate && !same) {
          auto& history = screen[i].history;
          if (fresh || screen[i].made != g_surfaces_made) history.valid = false;
          clock.frame = r.top_frame;
          if (!overdue && history.pair(clock.frame, tex_w, tex_h)) {
            --clock.frame;
            clock.gap = 1;
            shown = present(display, context, screen[i], image, rows[i], tex_w, tex_h, program,
                            vao, i, &swap, clock, picture, &buffer, pc, true);
            ++clock.frame;
            if (late_on && picture) clock.fill(i, acc);
            if (!shown) {
              LOG("FAIL top midpoint: EGL error 0x%x", eglGetError());
              break;
            }
          }
          if (!history.remember(image, clock.frame, tex_w, tex_h)) {
            LOG("FAIL top interpolation history");
            shown = false;
            break;
          }
        }
        if (g_opt.shot > 0 && r.k >= uint32_t(g_opt.shot) && (r.shot_done & (1u << i)) == 0)
          r.shot_done |= 1u << i, g_shot_due[i] = true;
        // With R3's counter on, every new picture's present time is collected too (never in a
        // measurement run: the counter is off there).
        if (!present(display, context, screen[i], image, rows[i], tex_w, tex_h, program, vao, i,
                     &swap, clock, picture && !(i == 0 && g_opt.interpolate && same), &buffer, pc)) {
          LOG("FAIL present display %d: EGL error 0x%x", g_opt.display[i], eglGetError());
          ok = false;
        }
        clock.frame = guest_frame, clock.gap = guest_gap; // the lower panel keeps its cadence
        r.shown_of[i] = of, presented = true;
        if (i == 1 && ok) g_menu_ready.store(true); // both screens hold a picture
        if (counted) app_shown += p1 - p0, app_present += now_ns() - p1;
      }
      const uint64_t rw = now_ns(), rc0 = late_on ? cpu_ns() : 0;
      {
        ledger::Scope rel(&ledger::render(), ledger::kRelease);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
      }
      if (late_on && presented)
        ++pcount.frames, pcount.release_wall += now_ns() - rw, pcount.release_cpu += cpu_ns() - rc0;
      if (counted) causes.present += now_ns() - p_all, window.present += now_ns() - p_all;
      if (late_on) { // present without its swaps and buffer waits
        const uint64_t all = now_ns() - p_all;
        acc.present += all > swap + buffer ? all - swap - buffer : 0;
        acc.swap += swap, acc.buffer += buffer;
      }
    }
    if (late_on && picture) { // the interval of each screen's new picture
      sched.sample();
      acc.render = sched.render_ns, acc.main = sched.main_ns, acc.all = sched.all_ns;
      for (int i = 0; i < 2; ++i) clock.fill(i, acc);
    }
    if (counted) app_present -= swap, app_swap += swap, causes.present -= swap, causes.swap += swap;
    if (counted) window.present -= swap, window.swap += swap;
    if (!shown) {
      end(r, "a screen could not be shown");
      boundary::request_stop(m);
      break;
    }
    const uint64_t t = now_ns();
    if (presented) last_present = t;
    if (first == 0) {
      first = t;
      measure_from = first + uint64_t(g_opt.warmup_s) * 1000000000ull;
      measure_to = measure_from + uint64_t(g_opt.measure_s) * 1000000000ull;
      LOG("first frame shown");
    }
    if (!stopping && t >= measure_from && ntimes == 0) measured_from_k = k - 1;
    if (!stopping && t >= measure_from && ntimes < max_times) times[ntimes++] = t;
    if (counted && g_opt.profile != 0) {
      causes.shown(t);
      window.shown(t);
      if (changed) causes.picture(t);
    }
    if (!stopping && g_opt.measure_s > 0 && t >= measure_to) {
      report(false);
      stopping = true;
      snprintf(r.ended, sizeof r.ended, "the measurement ended: the app asked the guest to stop");
      boundary::request_stop(m); // the frames already in the ring are still read
    }
  }
  if (counting && !stopping && g_opt.measure_s > 0) report(true);
  if (g_quit) {
// The activity ending is a normal exit, not a failure; a run another activity took over keeps
// its FAIL. The frames the stop leaves unread are counted in finish
// (Run::stopped_by_app), not judged as a mismatch.
    const char* why = g_quit_why.load();
    end(r, why);
    // The menu's "Quit game" is the player's own end as well.
    if (strcmp(why, kActivityEnded) == 0 || strcmp(why, kMenuQuit) == 0)
      r.ok = true, r.stopped_by_app = true;
  }
  sched.stop();
  clock.late_on = false;
  free(times);
  free(work);
}

#ifdef MSR_VULKAN
Run* g_vk_run = nullptr;  // the run the render thread plays, for vk_stopped()

// vkgl ends the process by name (a call or a case it does not have, a lost device): the run's END
// line and its log are written first, as a run that fails leaves them.
void vk_stopped(const char* why) {
  char line[2300];
  snprintf(line, sizeof line, "END STOP: %s", why);
  LOG("%s", line);
  if (g_vk_run == nullptr) return;
  char path[1300];
  write_log(*g_vk_run, line, "the app's END line", path, sizeof path);
  if (g_vk_run->child > 0 && !g_vk_run->exited) kill(g_vk_run->child, SIGKILL);
}
#endif

#ifdef MSR_VULKAN
// The pipelines earlier runs made are made again before the guest starts (vkgl.h). A start without the pipeline cache may take seconds; past
// kWaitForPipelinesMs the run starts and the threads go on, a draw then waiting only for its own.
constexpr uint64_t kWaitForPipelinesMs = 20000;
constexpr unsigned kPipelineThreads = 3;
void make_pipelines_ahead() {
  const uint64_t t0 = now_ns();
  vkgl::start_pipelines(kPipelineThreads);
  bool done = false;
  while (!(done = vkgl::wait_pipelines(50)) && !g_quit &&
         now_ns() - t0 < kWaitForPipelinesMs * 1000000u) {
  }
  const vkgl::PipelinesAhead a = vkgl::pipelines_ahead();
  LOG("vkgl: pipelines before play: %u of %u listed made, %u not, in %.0f ms%s, the longest "
      "%.1f ms", a.made, a.listed, a.failed, double(now_ns() - t0) / 1e6,
      done ? "" : " (still being made)", double(a.longest_ns) / 1e6);
}
#endif

// Ends whatever play got as far as, then logs the END line with why the run ended.
// how long finish waits for a guest to end by itself - after its own stop, or after
// the app asked it to stop - before it kills it. A guest that is asked ends at its next publish
// or audio wait, within a frame or two; one that has stopped only has its exit left.
constexpr uint64_t kGuestGraceMs = 1000;
// how long finish waits for a guest that was sent SIGTERM, before the SIGKILL.
constexpr uint64_t kTermGraceMs = 500;

// A run that did not end ok leaves the end of its guest's log and its END line in g_opt.logs, and
// the player's line names the file. Nothing here changes how the run ended: a directory refused
// or a write that fails is logged ("end log: not written") and the end screen comes as before.
void leave_end_log(const Run& r, const char* end_line) {
  char path[1300];
  if (write_log(r, end_line, "the app's END line", path, sizeof path))
    append_log_path(g_end_text, sizeof g_end_text, path);
}

void finish(Run& r) {
  g_menu_ready.store(false); // no picture of a game is left to stand behind the menu
  g_menu_open.store(false);
  wake_nice(r, false); // the render thread outlives the run
  run_nice(r, false); // the same
  run_cores(r, false); // lever (ii): the same
  bool& ok = r.ok;
  if (r.child > 0 && !r.exited) {
    int status = 0;
    if (r.m.control != nullptr && boundary::load(r.m.control->run_state) != boundary::kStopped)
      boundary::request_stop(r.m); // the guest sees it at its next publish or audio wait
// Waited for without blocking, then killed: the guest is our child, so its pid stays ours
// (a zombie) until waitpid takes it, and the kill cannot reach another process.
    const uint64_t t0 = now_ns();
    pid_t w = 0;
    while ((w = waitpid(r.child, &status, WNOHANG)) == 0 &&
           now_ns() - t0 < kGuestGraceMs * 1000000ull) {
      struct timespec t = {0, 5000000};
      nanosleep(&t, nullptr);
    }
    if (w == 0) {
// SIGTERM first - the guest's handler writes its kept svc lines and
// ends with 143 - then, if it is still there after kTermGraceMs, SIGKILL.
      kill(r.child, SIGTERM);
      const uint64_t t1 = now_ns();
      while ((w = waitpid(r.child, &status, WNOHANG)) == 0 &&
             now_ns() - t1 < kTermGraceMs * 1000000ull) {
        struct timespec t = {0, 5000000};
        nanosleep(&t, nullptr);
      }
      if (w == 0) kill(r.child, SIGKILL);
      LOG("FAIL the guest did not end within %llu ms of the stop request: %s",
          (unsigned long long)kGuestGraceMs,
          w == 0 ? "killed after SIGTERM did not end it" : "ended by SIGTERM");
      ok = false;
      if (w == 0)
        while ((w = waitpid(r.child, &status, 0)) < 0 && errno == EINTR) {
        }
    }
    r.exited = true;
    r.code = w == r.child ? (WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status)) : -1;
  }
  if (r.sink) audio::stop(); // no callback runs after this, and none reads the ring
// exit 3 is the guest's STOP (runtime/guest/main.cpp; hle_stop prints
// "guest: STOP <what>" first): a request the port has no implementation for. The run is FAIL by
// name, the STOP line goes to logcat and to the player. A renderer's stop (r.stop) came first
// and keeps its own text. ASSUMPTION: the save files are as the game's last finished write
// left them (each write request is done before the next request is taken, ipc_fs.cpp), so the
// player is told the save is kept; flips if a STOP comes part-way through a write .
  char guest_stop[200] = "";
  const bool guest_stopped = r.exited && r.code == 3 && r.stop[0] == '\0';
  if (guest_stopped) {
    last_guest_line(r.guest_log, "guest: STOP ", guest_stop, sizeof guest_stop);
    if (guest_stop[0] == '\0') snprintf(guest_stop, sizeof guest_stop, "(its log has no STOP line)");
    LOG("guest: STOP %s", guest_stop);
    end(r, "the guest stopped");
  }
  // The line the platform shows once the run has ended (g_end_text).
  if (guest_stopped)
    snprintf(g_end_text, sizeof g_end_text, "The game reached something this port does not do "
             "yet: %s. Your save is kept; the next start continues from it.", guest_stop);
  else if (strncmp(r.stop, "FAIL ", 5) == 0)
    snprintf(g_end_text, sizeof g_end_text, "The renderer failed: %s", r.stop + 5);
  else if (r.stop[0] != '\0')
    snprintf(g_end_text, sizeof g_end_text, "The game stopped; the renderer has no implementation "
             "for what it asked next: %s", r.stop);
  else
    snprintf(g_end_text, sizeof g_end_text, "The run ended (FAIL): %s", r.ended[0] ? r.ended : "?");
  if (r.m.control == nullptr) {
    char end_line[400];
    snprintf(end_line, sizeof end_line, "END FAIL: %s", r.ended);
    LOG("%s", end_line);
    leave_end_log(r, end_line);
    return;
  }
  const boundary::Control& c = *r.m.control;
  const uint32_t k = r.k;
  const int code = r.code;
  const bool sound = r.sound;
// A clean end has read every frame the guest published. A run the activity stopped leaves
// frames unread - at most the queue's slots; more is a frame lost while running.
  if (ok && r.stopped_by_app) {
    const uint32_t published = boundary::load(c.frame_seq);
    r.discarded = published - k;
    if (r.discarded > boundary::kFrameSlots) {
      LOG("FAIL frames read %u, published %u: more than the queue's %u slots unread", k, published,
          unsigned(boundary::kFrameSlots));
      ok = false;
    } else if (r.discarded != 0) {
      const size_t n = strlen(r.ended);
      snprintf(r.ended + n, sizeof r.ended - n, " (the stop left %u published frames unread)",
               r.discarded);
    }
  } else if (ok && k != boundary::load(c.frame_seq)) {
    LOG("FAIL frames read %u, published %u", k, boundary::load(c.frame_seq));
    ok = false;
  }
// The sound's counts: the rate is the frames read over the time from the first to the last; a
// broken ring index fails.
  const audio::Counts a = audio::counts();
  if (a.bad) {
    LOG("FAIL audio: the ring's audio_read %u is not within the ring behind audio_written %u",
        boundary::load(c.audio_read), boundary::load(c.audio_written));
    ok = false;
  }
  const double audio_rate = a.read > 1 && a.last_ns > a.first_ns
                                ? double(a.read - 1) * 1e9 / double(a.last_ns - a.first_ns)
                                : 0.0;
  char end_line[2048];
  snprintf(end_line, sizeof end_line, "END %s: frames read %u, published %u, done %u, timeouts guest %u app %u, run_state %u "
      "exit_code %d, guest exit %d; audio %s: frames read %u of %u written (%.2f a second), "
      "underruns %u (%llu frames of silence), xruns %d, guest audio timeouts %u dropped %u, "
      "callbacks %u of %d-%d frames, reopened %u; waits for a frame: the first %llu ms, the "
      "longest after it %llu ms; paused %u times for %llu ms (guest timeouts in them: frame queue "
      "%u, audio %u); not shown, a newer frame ready: %u; not shown, unchanged: %u; ended: %s",
      ok ? "ok" : "FAIL", k, c.frame_seq, c.frame_done, c.guest_timeouts, c.app_timeouts,
      c.run_state, c.exit_code, code, sound ? "on" : "off", a.read, c.audio_written, audio_rate,
      a.underruns, (unsigned long long)a.silent, a.xruns, c.audio_timeouts, c.audio_dropped,
      a.callbacks, a.min_frames, a.max_frames, a.reopened,
      (unsigned long long)(r.first_wait_ns / 1000000ull),
      (unsigned long long)(r.longest_wait_ns / 1000000ull), r.pauses,
      (unsigned long long)(r.paused_ns / 1000000ull), r.pause_guest_timeouts,
      r.pause_audio_timeouts, r.skipped, r.unchanged, r.ended[0] ? r.ended : "?");
  LOG("%s", end_line);
  if (r.stop[0] == '\0' && !guest_stopped) // the checks above may have failed the run
    snprintf(g_end_text, sizeof g_end_text, "The run ended%s: %s", ok ? "" : " (FAIL)",
             r.ended[0] ? r.ended : "?");
  if (!ok) leave_end_log(r, end_line);
}

// A player's run has ended (a renderer's or the guest's stop, a fault, its frames): the end
// line stays shown with a hint, and the render thread waits here - its context, the last frame
// and the run's boundary file kept - for a load chord: true when one asks for <states>/quick and
// that directory is there (the new run's start checks its parts, and a start that fails ends
// back here); false when the activity ends (g_quit). A save chord is refused with a note: no
// guest is left to save.
bool wait_for_load() {
  char dir[1300];
  snprintf(dir, sizeof dir, "%s/%s", g_opt.states, kQuickState);
  {
    std::lock_guard<std::mutex> l(g_note_mu);
    const size_t n = strlen(g_end_text);
    snprintf(g_end_text + n, sizeof g_end_text - n, " (SELECT+L3+R3 loads the last state)");
    g_ended.store(true);
  }
  LOG("state: the run has ended; SELECT+L3+R3 loads %s", dir);
  while (!g_quit) {
    const uint32_t want = g_state_want.exchange(0);
    if (want == boundary::kStateSave) note("save refused: the run has ended, no game to save");
    if (want == boundary::kStateLoad) {
      struct stat st;
      if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) return true;
      note("load refused: no state saved in %s", dir);
    }
    struct timespec t = {0, 20000000};
    nanosleep(&t, nullptr);
  }
  return false;
}

void* run(void*) {
  GpuTimer gpu_timer;
  DisplayClock clock;
// --- EGL: one context, a window surface per display --------------------------------------
  EGLDisplay display = platform::egl_display();
#ifdef MSR_VULKAN
  LOG("renderer: Vulkan (runtime/vkgl)");
  // The pipelines of earlier runs, beside the program binaries (play() makes the directory).
  pipeline_files(g_opt.files);
  vkgl::set_stop_handler(vk_stopped);
#else
  LOG("renderer: OpenGL ES");
#endif
  blocked::on = g_opt.profile == 4; // before the device opens: the Vulkan calls are marked then
  eglInitialize(display, nullptr, nullptr);
  const EGLint config_attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE,
                                   EGL_WINDOW_BIT,      EGL_RED_SIZE,        8,
                                   EGL_GREEN_SIZE,      8,                   EGL_BLUE_SIZE,
                                   8,                   EGL_NONE};
// The window surfaces' config: pick_window_config's 8-bit pick of all that match.
  EGLConfig config = nullptr;
  EGLint count = 0;
  {
    constexpr int kMax = 64;
    EGLConfig all[kMax];
    EGLint n = 0, rgba[kMax][4] = {};
    if (!eglChooseConfig(display, config_attribs, all, kMax, &n)) n = 0;
    const EGLint names[4] = {EGL_RED_SIZE, EGL_GREEN_SIZE, EGL_BLUE_SIZE, EGL_ALPHA_SIZE};
    for (int i = 0; i < n; ++i)
      for (int c = 0; c < 4; ++c) eglGetConfigAttrib(display, all[i], names[c], &rgba[i][c]);
    const int k = pick_window_config(rgba, n);
    if (k >= 0) config = all[k], count = 1;
    LOG("egl: window config %d of %d matching", k, int(n));
  }
  if (count == 1) {
    EGLint r = 0, g = 0, b = 0, a = 0, visual = 0;
    eglGetConfigAttrib(display, config, EGL_RED_SIZE, &r);
    eglGetConfigAttrib(display, config, EGL_GREEN_SIZE, &g);
    eglGetConfigAttrib(display, config, EGL_BLUE_SIZE, &b);
    eglGetConfigAttrib(display, config, EGL_ALPHA_SIZE, &a);
    eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &visual);
    LOG("egl: config R%d G%d B%d A%d native visual %d", r, g, b, a, visual);
  }
// OpenGL ES 3.2, or 3.1 where 3.2 is refused (glcompat.h); glcompat::prepare checks the 3.1
// context's extensions once it is current.
  EGLContext context =
      count == 1 ? glcompat::create_context(display, config, EGL_NO_CONTEXT) : EGL_NO_CONTEXT;
  Screen screen[2];
  // The context is current without a surface except while presenting (the globals' comment):
  // EGL_KHR_surfaceless_context; without it the run ends.
  const char* egl_ext = eglQueryString(display, EGL_EXTENSIONS);
  const bool surfaceless =
      egl_ext != nullptr && strstr(egl_ext, "EGL_KHR_surfaceless_context") != nullptr;
  bool made = false;
  {
    std::lock_guard<std::mutex> l(g_present_mu);
    g_display = display, g_context = context, g_config = config; // stop() destroys them
    made = count == 1 && context != EGL_NO_CONTEXT && (g_paused || make_surfaces());
  }
  if (!made || !surfaceless ||
      !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
    LOG("FAIL EGL: configs %d, EGL_KHR_surfaceless_context %s, error 0x%x", count,
        surfaceless ? "yes" : "no", eglGetError());
    LOG("END FAIL: start-up: no EGL context or surface");
    return nullptr;
  }
  LOG("GL_RENDERER %s GL_VERSION %s", glGetString(GL_RENDERER), glGetString(GL_VERSION));
  if (const char* why = nullptr; !glcompat::prepare(&why)) {
    LOG("FAIL OpenGL ES 3.%d: %s", glcompat::minor(), why);
    LOG("END FAIL: start-up: the GPU's OpenGL ES lacks what the renderer needs");
    return nullptr;
  }
  clock.open(egl_ext);
  {
// Whether GPU timer queries exist here (the stage breakdown uses glFinish).
    const char* ext = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    const bool timer = ext != nullptr && strstr(ext, "GL_EXT_disjoint_timer_query") != nullptr;
    LOG("GL_EXT_disjoint_timer_query %s", timer ? "yes" : "no");
    gpu_timer.open(profile_has(core::kProfileOffGpuTimer), timer);
    if (g_opt.profile != 0 && !profile_has(core::kProfileOffGpuTimer))
      LOG("GPU timer: left out of this measured run (profile-off %d): no TIME_ELAPSED queries",
          g_opt.profile_off);
  }
  profile::on = profile_has(core::kProfileOffStages);
  profile::finish = g_opt.profile == 2;
  if (profile::on) {
    // A texture miss of 50 ms or more gets a TEXMISS line (profile.h, TexMiss). The memory
    // counters are read before every miss only when a read costs under 0.05 ms here; else the
    // WINDOW line's mark is the before.
    // ASSUMPTION: a memory-counter read averaging under 0.05 ms (50 us) is cheap enough to do
    // before every texture miss; flips if a device's read costs more and slows misses, or if
    // reading only once a second hides which miss changed the counters.
    profile::tex_slow_ns = 50000000;
    profile::MemStat probe;
    const uint64_t t0 = now_ns();
    for (int i = 0; i < 16; ++i) profile::memstat_read(&probe);
    const double us = double(now_ns() - t0) / 16e3;
    profile::tex_mem_each = probe.ok && us < 50.0;
    profile::tex_mem_mark();
    LOG("TEXMISS: texture misses of 50 ms or more logged; the memory counters %s (a read %.1f us)",
        !probe.ok ? "not readable" : profile::tex_mem_each ? "read before every miss"
                                                         : "read once a second",
        us);
  }
  pipeline::levers = pipeline::renderer_levers(uint32_t(g_opt.lever));
// Before the session's first bind (targets.h: not changed while a Targets is in use).
  targets::native_screens = g_opt.native == 1 || g_opt.native == 2;
  targets::twice_screens = g_opt.native == 2;
  for (int i = 0; i < 2; ++i)
    if (g_opt.native == 1 && g_opt.screen_w[i] > 0 && g_opt.screen_h[i] > 0)
      targets::screen_size[i][0] = uint32_t(g_opt.screen_h[i]), targets::screen_size[i][1] = uint32_t(g_opt.screen_w[i]);
  if (g_opt.native == 1)
    LOG("native: the screens rendered at the panels' size, top %ux%u bottom %ux%u (--ei native 1)",
        targets::screen_size[0][1], targets::screen_size[0][0], targets::screen_size[1][1],
        targets::screen_size[1][0]);
  if (g_opt.native == 2) LOG("native: each screen rendered at twice its size, the top reduced to its place (--ei native 2)");
  if (g_opt.depthcheck != 0) {
// The read-back of runtime/pica's depth/stencil buffers on this GPU (targets.h): all 2^24
// depths, 16 textures of 1024x1024; logs the conversion chosen and every part that differs.
    targets::Targets probe(nullptr);
    uint32_t parts_exact = 0;
    const uint64_t t0 = now_ns();
    for (uint32_t part = 0; part < 16; ++part) {
      if (probe.depth_check(part << 20, 1u << 20, 1)) ++parts_exact;
      else LOG("DEPTHCHECK part %u: %s", part, probe.gl_failure());
    }
    LOG("DEPTHCHECK conversion %d: %u of 16 parts exact (%.0f ms)", probe.depth_conversion(),
        parts_exact, double(now_ns() - t0) / 1e6);
  }
  const GLuint program = glCreateProgram();
  glAttachShader(program, compile(GL_VERTEX_SHADER, blit::kVertex));
  glAttachShader(program, compile(GL_FRAGMENT_SHADER, blit::kFragment));
  glLinkProgram(program);
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "image"), 0);
  GLuint vao;
  glGenVertexArrays(1, &vao);
  if (g_opt.interpolate < 0 || g_opt.interpolate > 1) {
    LOG("END FAIL: interpolate %d: expected 0 or 1", g_opt.interpolate);
    return nullptr;
  }
  if (g_opt.interpolate && (!screen[0].history.init(compile) || !screen[0].history.warm(vao))) {
    LOG("END FAIL: top interpolation shader or resource initialization");
    return nullptr;
  }

// --- the boundary and the guest (play) ---------------------------------------------------
// The names the extras give: files of the app's private storage only. The romfs name is what
// comes before its first ':'; the guest checks <offset>:<size> itself. The input script is
// optional like the image; the guest checks its lines itself.
  // The imported RomFS is exactly <files>/game/romfs.bin from offset 0 (game_romfs.h), with
  // <files>/game/code.elf as its image, and alone: no image, romfs or packaged RomFS beside it.
  if (g_opt.game_romfs[0] != '\0' &&
      (g_opt.image[0] != '\0' || g_opt.romfs[0] != '\0' || g_opt.absolute_romfs[0] != '\0' ||
       !game_romfs_ok(g_opt.game_romfs, g_opt.files))) {
    LOG("FAIL imported romfs \"%s\" is not \"%s/game/romfs.bin:0:<size>\" or comes with image "
        "\"%s\" or romfs \"%s\"", g_opt.game_romfs, g_opt.files, g_opt.image, g_opt.romfs);
    LOG("END FAIL: start-up: the imported RomFS is not the app's own files/game/romfs.bin");
    return nullptr;
  }
  // The shared save folder only for an imported game, only in the shape Main.java makes.
  if (g_opt.shared_save[0] != '\0' &&
      (g_opt.game_romfs[0] == '\0' || !shared_save_path_ok(g_opt.shared_save))) {
    LOG("FAIL shared save \"%s\" is not /storage/.../Samus-Returns/saves or comes without an "
        "imported RomFS", g_opt.shared_save);
    LOG("END FAIL: start-up: the save folder is not the app's own shared folder");
    return nullptr;
  }
  if (g_opt.shared_save[0] != '\0'
          ? !shared_states_path(g_opt.shared_save, g_opt.states, sizeof g_opt.states)
          : size_t(snprintf(g_opt.states, sizeof g_opt.states, "%s/states", g_opt.files)) >=
                sizeof g_opt.states) {
    LOG("END FAIL: start-up: the states directory's path is too long");
    return nullptr;
  }
  if (g_opt.shared_save[0] != '\0'
          ? !shared_logs_path(g_opt.shared_save, g_opt.logs, sizeof g_opt.logs)
          : size_t(snprintf(g_opt.logs, sizeof g_opt.logs, "%s/logs", g_opt.files)) >=
                sizeof g_opt.logs) {
    LOG("end log: the logs directory's path is too long; no run leaves a log");
    g_opt.logs[0] = '\0';
  }
  const char* colon = strchr(g_opt.romfs, ':');
  if ((g_opt.image[0] != '\0' && !plain_name(g_opt.image, strlen(g_opt.image))) ||
      (g_opt.romfs[0] != '\0' && (colon == nullptr || !plain_name(g_opt.romfs, size_t(colon - g_opt.romfs)))) ||
      !plain_name(g_opt.save, strlen(g_opt.save)) ||
      (g_opt.input[0] != '\0' && !plain_name(g_opt.input, strlen(g_opt.input))) ||
      (g_opt.state[0] != '\0' && !plain_name(g_opt.state, strlen(g_opt.state)))) {
    LOG("FAIL image \"%s\", romfs \"%s\", save \"%s\", input \"%s\", state \"%s\": each "
        "must name a file in %s", g_opt.image, g_opt.romfs, g_opt.save, g_opt.input, g_opt.state,
        g_opt.files);
    LOG("END FAIL: start-up: an extra names no plain file");
    return nullptr;
  }
// --es fault <name> forces one start-up failure on the device, where it cannot be made
// otherwise: "session" (no replay session), "spawn" (posix_spawn fails).
  if (strcmp(g_opt.fault, "") != 0 && strcmp(g_opt.fault, "session") != 0 &&
      strcmp(g_opt.fault, "spawn") != 0) {
    LOG("FAIL fault \"%s\": not one of session, spawn", g_opt.fault);
    LOG("END FAIL: start-up: an unknown fault");
    return nullptr;
  }
#ifdef MSR_VULKAN
  make_pipelines_ahead();
#endif
  // A run the player plays (not measured, not profiled, no input script): after its end, a load
  // chord starts a run from the last state (wait_for_load).
  const bool player = g_opt.measure_s <= 0 && g_opt.profile == 0 && g_opt.input[0] == '\0';
  // --es state <name> starts the run from <states>/<name>; a load the guest took (play, the
  // player's SELECT+L3+R3) ends this run and starts the next from that state - a new guest (it
  // cannot replace its threads in place, boundary.h "Savestates"), boundary file and session.
  // Each run has its own END line.
  char from[1300] = "";
  if (g_opt.state[0] != '\0') snprintf(from, sizeof from, "%s/%s", g_opt.states, g_opt.state);
  for (;;) {
    Run r;
    snprintf(r.from, sizeof r.from, "%s", from);
#ifdef MSR_VULKAN
    g_vk_run = &r;
    vkgl::take_pipeline_times();
    const vkgl::Stats before = vkgl::stats();
#endif
    screen[0].history.valid = false;
    play(r, display, context, screen, program, vao, gpu_timer, clock);
    finish(r);
#ifdef MSR_VULKAN
    g_vk_run = nullptr;
    {
      const vkgl::PipelineTimes made = vkgl::take_pipeline_times();
      const vkgl::Stats& now = vkgl::stats();
      LOG("vkgl: pipelines made during the run %llu, the longest %.1f ms, all %.1f ms, %llu of "
          "them listed; draws that waited for one being made %llu, the longest %.1f ms; submissions held "
          "for one %llu, %.1f ms, the longest %.1f ms; draws %llu, "
          "render passes %llu, submissions %llu (%llu at the bound), waits for a ring slot "
          "%llu (%.1f ms), for a "
          "result %llu, descriptor sets made %llu, uploads %llu (%.1f MiB)",
          (unsigned long long)made.made, double(made.longest_ns) / 1e6, double(made.all_ns) / 1e6,
          (unsigned long long)made.listed, (unsigned long long)made.waits,
          double(made.longest_wait_ns) / 1e6, (unsigned long long)made.held,
          double(made.held_ns) / 1e6, double(made.longest_held_ns) / 1e6,
          (unsigned long long)(now.draws - before.draws),
          (unsigned long long)(now.passes - before.passes),
          (unsigned long long)(now.submits - before.submits),
          (unsigned long long)(now.bound_submits - before.bound_submits),
          (unsigned long long)(now.ring_waits - before.ring_waits),
          double(now.ring_wait_ns - before.ring_wait_ns) / 1e6,
          (unsigned long long)(now.finishes - before.finishes),
          (unsigned long long)(now.descriptor_sets - before.descriptor_sets),
          (unsigned long long)(now.uploads - before.uploads),
          double(now.upload_bytes - before.upload_bytes) / 1048576.0);
      vkgl::save_pipeline_cache();
    }
#endif
    if (r.session != nullptr) {
      // What draw-once did (runtime/pica/replay/once.h, lever bit 7 turns it off).
      const once::Counts& c = session_once_counts(r.session);
      LOG("ONCE: frames walked %llu, with draws left out %llu, given up %llu; draws %llu, left "
          "out %llu; restores %llu, handed over %llu, in memory %llu; redirects %llu, left owed %llu; numbering "
          "%.1f ms on its thread, the render thread waited %.1f ms for plans",
          (unsigned long long)c.frames, (unsigned long long)c.planned,
          (unsigned long long)c.refused, (unsigned long long)c.draws,
          (unsigned long long)c.skipped, (unsigned long long)c.restores,
          (unsigned long long)c.swaps, (unsigned long long)c.by_memory,
          (unsigned long long)c.redirects, (unsigned long long)c.owed, double(c.ns) / 1e6,
          double(c.wait_ns) / 1e6);
      session_close(r.session); // its GL objects: the context is current
    }
    const bool taken = r.load_next[0] != '\0' && r.ok && r.code == 7 && !g_quit;
    if (!taken && (!player || g_quit || !wait_for_load())) {
      g_boundary = std::move(r.m); // stop unmaps it (also one create left half made)
      break;
    }
    // The next run's boundary file is made at the same path: this one is unmapped first, once
    // no UI-thread write into it is in flight (input_attach).
    input_attach(nullptr);
    if (r.m.base != nullptr) munmap(r.m.base, boundary::kFileBytes);
    if (r.m.fd >= 0) close(r.m.fd);
    if (taken) snprintf(from, sizeof from, "%s", r.load_next);
    else snprintf(from, sizeof from, "%s/%s", g_opt.states, kQuickState);
    {
      std::lock_guard<std::mutex> l(g_note_mu);
      g_end_text[0] = '\0';
      g_ended.store(false);
    }
    note("loading %s: a new guest and renderer start from it", from);
  }
// The last frame stays on both screens until the activity ends.
  return nullptr;
}

// The intent's --ei gyro (0 off, any other value on), gyrosens (percent of the device's turn
// given to the game, 1-1000) and gyroinvert (bit 0 yaw, bit 1 pitch; other bits ignored) as
// motion_core's options. A sensitivity out of its range is not made up into one: the line names
// it and aiming by motion is off for the run.
motion::Config motion_options(int gyro, int sens, int invert) {
  motion::Config c;
  c.enable = gyro != 0;
  c.sens_pct = sens;
  c.invert = uint32_t(invert) & 3u;
  if (!c.enable) LOG("motion: --ei gyro 0: aiming by motion is off");
  if (c.enable && (sens < 1 || sens > 1000)) {
    LOG("motion: FAIL --ei gyrosens %d is not 1-1000: aiming by motion is off", sens);
    c.enable = false;
  }
  return c;
}

void* run_thread(void*) {
  run(nullptr);
  if (g_display != EGL_NO_DISPLAY)
    eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglReleaseThread();
  if (g_end_text[0] == '\0') // a start-up failure, which ends before finish
    snprintf(g_end_text, sizeof g_end_text,
             "The run ended (FAIL) at its start; the log (logcat -s MSR) says why");
  g_running.store(false);
  return nullptr;
}

// Ends the run start made last, if its thread still lives (`why` is its END line's `ended:`),
// joins the thread, and releases what the run left: the boundary file (input first stops writing
// to it: input.cpp writes on this same thread), the EGL surfaces and the context, the windows. On
// the UI thread.
void release_run(const char* why) {
  motion_stop(); // the sensor thread ends with the run it was started for
  if (g_thread_live) {
    {
      std::lock_guard<std::mutex> l(g_present_mu);
      g_quit_why.store(why);
      g_quit.store(true);
    }
    g_resume_cv.notify_all(); // a paused run wakes and ends
    pthread_join(g_thread, nullptr);
    g_thread_live = false;
  }
  input_attach(nullptr);
  if (g_boundary.base != nullptr) munmap(g_boundary.base, boundary::kFileBytes);
  if (g_boundary.fd >= 0) close(g_boundary.fd);
  g_boundary = boundary::Map();
  std::lock_guard<std::mutex> l(g_present_mu);
  drop_surfaces();
  if (g_context != EGL_NO_CONTEXT) eglDestroyContext(g_display, g_context);
  g_context = EGL_NO_CONTEXT;
  g_paused = false;
}

} // namespace

// --- The core's entry points (app_core.h), on the platform's UI thread ----------------------
namespace core {

void end_older_run() {
  if (g_run_id == 0) return;
  LOG("start: run %llu is still held by an activity that has not ended: it is ended first",
      (unsigned long long)g_run_id);
  release_run("a newer activity started a run");
  LOG("stopped: run %llu, its guest, its sink, the boundary file, EGL and the windows are "
      "released", (unsigned long long)g_run_id);
  g_run_id = 0;
}

uint64_t start(const Start& a) {
  auto refuse = [](const char* what) -> uint64_t {
    LOG("FAIL %s is not supported in this build: the start is refused", what);
    std::lock_guard<std::mutex> l(g_present_mu);
    for (int w = 0; w < 2; ++w) platform::release_window(w);
    return 0;
  };
  if (a.apk_romfs != nullptr && a.apk_romfs[0] != '\0')
    return refuse("the packaged RomFS extra (apk_romfs)");
  if (a.source_dir != nullptr && a.source_dir[0] != '\0')
    return refuse("the packaged source directory (source_dir)");
  const bool has_abs_romfs = a.absolute_romfs != nullptr && a.absolute_romfs[0] != '\0';
  if (has_abs_romfs && a.romfs != nullptr && a.romfs[0] != '\0')
    return refuse("both a plain RomFS name (romfs) and an absolute RomFS spec (absolute_romfs)");
  if (has_abs_romfs && !absolute_romfs_ok(a.absolute_romfs))
    return refuse("an absolute RomFS spec (absolute_romfs) that is not <absolute path>:<decimal "
                  "offset>:<decimal size>");
// A string longer than its buffer is refused, not cut (a cut name could name another file).
  const char* const from[] = {a.files, a.libs, a.image, a.romfs, a.save, a.input, a.fault,
                              a.state, a.language, a.absolute_romfs, a.shared_save,
                              a.game_romfs};
  char* const to[] = {g_opt.files, g_opt.libs, g_opt.image, g_opt.romfs, g_opt.save, g_opt.input,
                      g_opt.fault, g_opt.state, g_opt.language, g_opt.absolute_romfs,
                      g_opt.shared_save, g_opt.game_romfs};
  const size_t size[] = {sizeof g_opt.files, sizeof g_opt.libs, sizeof g_opt.image,
                         sizeof g_opt.romfs, sizeof g_opt.save, sizeof g_opt.input,
                         sizeof g_opt.fault, sizeof g_opt.state, sizeof g_opt.language,
                         sizeof g_opt.absolute_romfs, sizeof g_opt.shared_save,
                         sizeof g_opt.game_romfs};
  for (int i = 0; i < 12; ++i) {
    const char* const text = from[i] != nullptr ? from[i] : "";
    if (size_t(snprintf(to[i], size[i], "%s", text)) >= size[i]) {
      LOG("FAIL an extra or a directory name is longer than %zu bytes: %s", size[i] - 1, text);
      std::lock_guard<std::mutex> l(g_present_mu);
      for (int w = 0; w < 2; ++w) platform::release_window(w);
      return 0;
    }
  }
  g_opt.frames = a.frames, g_opt.interval = a.interval, g_opt.warmup_s = a.warmup_s;
  g_opt.measure_s = a.measure_s, g_opt.wait_ms = a.wait_ms, g_opt.depthcheck = a.depthcheck;
  g_opt.profile = a.profile;
  g_opt.profile_off = a.profile_off;
  g_opt.pace = a.pace;
  g_opt.preload = a.preload;
  g_opt.preload_limit = a.preload_limit;
  g_opt.preload_reserve_mb = a.preload_reserve_mb;
  g_opt.audio = a.audio, g_opt.audio_hw = a.audio_hw;
  g_opt.stretch = a.stretch;
  g_opt.quiet_ms = a.quiet_ms;
  g_opt.skip = a.skip;
  g_opt.stop_frame = a.stop_frame;
  g_opt.pica_stop_frame = a.pica_stop_frame;
  g_opt.place = a.place & (kPlaceNice | kPlaceCores); // Place bits, others ignored
  g_opt.lever = resolve_lever(a.lever, g_opt.image[0] == '\0' && g_opt.game_romfs[0] == '\0');
  g_opt.native = resolve_native(a.native_res);
  for (int i = 0; i < 2; ++i) g_opt.screen_w[i] = a.screen_w[i], g_opt.screen_h[i] = a.screen_h[i];
  g_opt.interpolate = a.interpolate;
  g_opt.smooth = a.smooth;
  g_opt.shot = a.shot;
  g_opt.gyro = motion_options(a.gyro, a.gyro_sens, a.gyro_invert);
  g_opt.display[0] = a.top_display, g_opt.display[1] = a.bottom_display;
// R3's counter, hidden at the start, and never shown in a measurement run - unless --ei
// counter 1 asks for it, which shows it from the start, in any run, and lets R3 toggle it there.
  g_counter.store(a.counter_on == 1);
  g_counter_drawn.store(-1);
  g_counter_allowed.store(a.counter_on == 1 ||
                          (a.measure_s <= 0 && a.profile == 0 && g_opt.input[0] == '\0'));
  if (a.counter_on == 1) LOG("counter: shown from the start (--ei counter 1)");
  g_quit.store(false);
  g_quit_why.store("the activity ended");
  g_end_text[0] = '\0';
  g_ended.store(false);
  g_state_want.store(0); // a chord of an earlier run is not this run's
  // The in-game menu: its settings file gives the stick's dead zone and the top screen's size the
  // player chose for the next start; the counter is this run's as the platform started it.
  {
    std::lock_guard<std::mutex> l(g_menu_mu);
    g_menu_open.store(false);
    g_menu_ready.store(false);
    g_menu_nkeys = 0;
  }
  char settings[1300];
  menu_settings_path(settings, sizeof settings);
  g_menu = menu::State();
  menu::load(settings, &g_menu.set);
  g_menu.set.counter = a.counter_on == 1 ? 1 : 0;
  input_dead_zone(g_menu.set.dead_zone);
  g_menu_language_now = g_menu.set.language;
  g_menu_render_now = g_opt.native != 1 ? 0 : -1;
  for (int i = 0; i < menu::kRenders && g_opt.native == 1; ++i) {
    const menu::Render& m = menu::kRenderList[i];
    const int w = m.render[0] != 0 ? m.render[0] : 1024, h = m.render[1] != 0 ? m.render[1] : 768;
    if (m.native == 1 && g_opt.screen_w[0] == w && g_opt.screen_h[0] == h)
      g_menu_render_now = i;
  }
  {
    std::lock_guard<std::mutex> l(g_note_mu);
    g_note[0] = '\0';
    g_note_shown = g_note_seq;
  }
  g_running.store(true);
  g_thread_live = pthread_create(&g_thread, nullptr, run_thread, nullptr) == 0;
  if (!g_thread_live) {
    snprintf(g_end_text, sizeof g_end_text, "The run did not start: no render thread");
    g_running.store(false);
    LOG("FAIL start: no render thread");
  }
  g_run_id = ++g_runs; // released by its stop even without a thread (the windows)
  // The gyroscope's thread, for the run's whole life (release_run stops it).
  if (g_thread_live) motion_start(g_opt.gyro);
  LOG("run %llu started", (unsigned long long)g_run_id);
  return g_run_id;
}

bool menu_toggle() {
  std::lock_guard<std::mutex> l(g_menu_mu);
  if (g_menu_open.load()) {
    if (g_menu_nkeys < int(sizeof g_menu_keys / sizeof g_menu_keys[0]))
      g_menu_keys[g_menu_nkeys++] = menu::kKeyToggle;
    g_menu_cv.notify_all();
    return false;
  }
  if (!g_menu_ready.load() || !g_running.load() || g_ended.load() || g_quit.load()) {
    LOG("menu: not opened: the run shows no picture yet, or has ended");
    return false;
  }
  g_menu_nkeys = 0;
  g_menu_open.store(true);
  return true;
}

bool menu_showing() { return g_menu_open.load(); }

void menu_key(int key) {
  std::lock_guard<std::mutex> l(g_menu_mu);
  if (!g_menu_open.load()) return;
  if (g_menu_nkeys < int(sizeof g_menu_keys / sizeof g_menu_keys[0]))
    g_menu_keys[g_menu_nkeys++] = key;
  g_menu_cv.notify_all();
}

void counter() {
  if (!g_counter_allowed.load()) {
    LOG("counter: not in a measurement run (--ei measure, --ei profile or --es input)");
    return;
  }
  const bool on = !g_counter.load();
  g_counter.store(on);
  if (on) LOG("counter: shown");
  else LOG("counter: hidden; it showed %d new pictures a second last", g_counter_drawn.load());
}

const char* note(uint64_t id) {
  if (id != g_run_id) return nullptr;
  static char line[sizeof g_note]; // the UI thread's only (tests/app/fake/jni.h keeps the pointer)
  {
    std::lock_guard<std::mutex> l(g_note_mu);
    if (g_note_seq == g_note_shown) return nullptr;
    g_note_shown = g_note_seq;
    snprintf(line, sizeof line, "%s", g_note);
  }
  return line;
}

bool running(uint64_t id) { return id == g_run_id && g_running.load() && !g_ended.load(); }

const char* ended(uint64_t id) {
  if (id != g_run_id) return nullptr;
  static char line[sizeof g_end_text]; // the UI thread's only, as note's
  std::lock_guard<std::mutex> l(g_note_mu);
  if (g_running.load() && !g_ended.load()) return nullptr;
  snprintf(line, sizeof line, "%s", g_end_text);
  return line;
}

void pause(uint64_t id) {
  if (id != g_run_id) return;
  std::lock_guard<std::mutex> l(g_present_mu);
  if (g_paused) return;
  g_paused = true;
  drop_surfaces();
  motion_pause(); // the sensors off while the game is off the screen
  LOG("pause: run %llu, the surfaces are released", (unsigned long long)g_run_id);
}

void resume(uint64_t id, void (*attach)(void* ctx), void* ctx) {
  if (id != g_run_id) return;
  {
    std::lock_guard<std::mutex> l(g_present_mu);
    if (!g_paused) return;
    if (attach != nullptr) attach(ctx);
// Before the render thread has its EGL display it makes the surfaces itself (run).
    const bool egl = g_display != EGL_NO_DISPLAY && g_context != EGL_NO_CONTEXT;
    const bool made = egl && make_surfaces();
    g_paused = false;
    motion_resume(); // the sensors on; their first event only re-anchors (motion.h)
    LOG("resume: run %llu, surfaces %s", (unsigned long long)g_run_id,
        !egl ? "left to the render thread" : made ? "made" : "FAIL not made");
  }
  g_resume_cv.notify_all();
}

void stop(uint64_t id) {
  if (id != g_run_id) {
    LOG("stop: run %llu was already ended and released (the current run is %llu)",
        (unsigned long long)id, (unsigned long long)g_run_id);
    return;
  }
  release_run("the activity ended");
  g_run_id = 0;
  LOG("stopped: the run, its guest, its sink, the boundary file, EGL and the windows are released");
}

} // namespace core
