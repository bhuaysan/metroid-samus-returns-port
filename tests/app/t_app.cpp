// Host test of the app's run (app/jni/app.cpp, app_core.h, ledger.h, queue_phase.h, input_core.cpp,
// app_android.cpp, input.cpp, motion.cpp and motion_core.cpp): the app files compiled against
// the stand-ins of tests/app/fake/ and tests/app/fake_*.cpp (tests/app/fake.h), started through
// the app's own JNI entry points. The guest it starts is tests/app/fake_guest.cpp, a host program
// that does what the image's name says. One case per process: t_app <case> <scratch dir>
// <fake guest>. Prints "PASS <case>" last, or "FAIL <case>: ..." and exits 1.

// The cases cover: the run itself and its start-up failures (normal, exit, session-fails/fault,
// spawn-fails/fault, boundary-fails, quiet, quiet-stubborn, slow); the activity's end, pause,
// resume and takeover (restart, activity-end, pause*, takeover*, stop-in-startup); the EGL
// config, context and surfaces (window-config-*, no-surfaceless, gles-lacking); the frame loop,
// skip rules, presents and blit placement (present-newest/cap/all, skip-rules, skip-*,
// present-changed*, ship-layout, panel-layout, defaults, native-*, gyro*, touch-*); the display
// clock and reporting (present-queue*, measure-pictures/display/present/ontime/late/refresh/partial,
// measure-gpu-*, measure-compositor*, measure-phase*, queue-phase, late-cause, late-unmeasured,
// timer-fails, egl-ext-order); the wake sound and scheduling (wake-audio, wake-ring, wake-held*,
// wake-nice*, place-*); the counter and status (counter*, mark, focus-lost, end-text, guest-stop,
// end-log-*, stop-frame, language, left-out, pica-stop-frame); private save/shader directories
// (save-*, shader-*); and refused starts (refused-extra, resume-unpaused).
// Every case: no EGL misuse (tests/app/fake.h, egl_misuse).
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <initializer_list>

#include <EGL/egl.h>
#include <android/sensor.h>
#include <jni.h>
#include <sys/mman.h>

#include "../../runtime/shared/boundary.h"

#include "blit.h"
#include "fake.h"
#include "ontime.h"
#include "queue_phase.h"
#include "pipeline.h"
#include "targets.h"
#include "shared_save.h"

extern "C" jlong Java_dev_msr_app_Main_start(
    JNIEnv* env, jclass, jobject top, jobject bottom, jint top_display, jint bottom_display,
    jstring files, jstring libs, jint frames, jint interval, jint warmup_s, jint measure_s,
    jint wait_ms, jint depthcheck, jint profile, jint audio, jint audio_hw, jint stretch,
    jstring image,
    jstring romfs, jstring save, jstring input, jstring fault, jint quiet_ms, jint skip,
    jint counter, jint place, jint lever, jint native_res, jstring state, jint gyro,
    jint gyro_sens, jint gyro_invert, jstring apk_romfs, jstring source_dir, jstring shared_save,
    jstring game_romfs, jstring language, jint interpolate, jint stop_frame, jint pica_stop_frame);
extern "C" jstring Java_dev_msr_app_Main_importGame(JNIEnv*, jclass, jstring, jstring, jlong);
extern "C" jlong Java_dev_msr_app_Main_importDone(JNIEnv*, jclass);
extern "C" jlong Java_dev_msr_app_Main_importTotal(JNIEnv*, jclass);
extern "C" void Java_dev_msr_app_Main_importStop(JNIEnv*, jclass, jlong);
extern "C" void Java_dev_msr_app_Main_stop(JNIEnv*, jclass, jlong);
extern "C" void Java_dev_msr_app_Input_thumb(JNIEnv*, jclass, jint, jboolean);
extern "C" void Java_dev_msr_app_Input_pad(JNIEnv*, jclass, jint);
extern "C" void Java_dev_msr_app_Input_stick(JNIEnv*, jclass, jfloat, jfloat);
extern "C" jstring Java_dev_msr_app_Main_note(JNIEnv*, jclass, jlong);
extern "C" void Java_dev_msr_app_Input_touch(JNIEnv*, jclass, jboolean, jfloat, jfloat);
extern "C" void Java_dev_msr_app_Input_mark(JNIEnv*, jclass);
extern "C" void Java_dev_msr_app_Input_counter(JNIEnv*, jclass);
extern "C" void Java_dev_msr_app_Input_lost(JNIEnv*, jclass);
extern "C" jboolean Java_dev_msr_app_Main_running(JNIEnv*, jclass, jlong);
extern "C" jstring Java_dev_msr_app_Main_ended(JNIEnv*, jclass, jlong);
extern "C" void Java_dev_msr_app_Main_pause(JNIEnv*, jclass, jlong);
extern "C" void Java_dev_msr_app_Main_resume(JNIEnv*, jclass, jlong, jobject, jobject);
bool skip_present(int rule, uint32_t newer, uint32_t in_row, bool changed, bool overdue = false); // app.cpp
int64_t picture_refresh(int64_t last, int64_t now, int64_t deadline, int64_t latency,
                        int64_t period, int64_t spacing, int64_t margin); // app.cpp
int64_t queue_margin(int native); // app.cpp
int64_t picture_margin(int native, bool paired, int64_t period); // app.cpp
int64_t picture_spacing(unsigned lever); // app.cpp
int64_t vblank_spacing(int64_t spacing, int64_t distance); // app.cpp, Start::pace 1
bool top_fills_panel(unsigned lever); // app.cpp
int resolve_lever(int given, bool synthetic = false); // app.cpp
int resolve_native(int given); // app.cpp
int pick_window_config(const EGLint (*rgba)[4], int n); // app.cpp
int late_cause(int64_t target, int64_t latency, int64_t period, const int64_t t[5],
               int64_t* delay); // app.cpp
struct WakeStep { // app.cpp
  int phase;
  bool start;
  uint32_t high_water;
  uint32_t streak;
};
WakeStep wake_audio(int phase, uint32_t unread, uint32_t ring, uint32_t mark, uint64_t since,
                    uint32_t streak, bool underran);
bool wake_skip_present(int phase, uint32_t unread, uint32_t mark, uint32_t newer, bool must_show);
void append_log_path(char* text, size_t size, const char* path); // app.cpp

namespace {

int failures = 0;
const char* g_case = "";
char g_files[1200], g_libs[1200];

void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL %s: %s\n", g_case, what);
  ++failures;
}

jstring js(const char* s) { return reinterpret_cast<jstring>(const_cast<char*>(s)); }

struct Args {
  const char* image = "frames";
  int frames = 5;
  int audio = 1;
  const char* fault = "";
  int quiet = 5000;
  int depthcheck = 0;
  int warmup = 0, measure = 0, profile = 0;
  int skip = 0;
  int interval = 1;
  const char* input = "";
  int counter = 0;
  int place = 0;
  int lever = 0;
  int native = 0;
  int stretch = 1;
  const char* state = "";
  int gyro = 1, gyrosens = 100, gyroinvert = 0;
  const char* romfs = "";
  const char* apk_romfs = "";
  const char* source_dir = "";
  const char* shared_save = "";
  const char* game_romfs = "";
  const char* language = "";
  int interpolate = 0;
  int stop_frame = 0;
  int pica_stop_frame = 0;
};

JNIEnv g_env;
int g_surface[2];
jlong g_run = 0; // the run start() made last

void put_file(const char* path, const char* text);
jlong start(const Args& a) {
  g_run = Java_dev_msr_app_Main_start(
      &g_env, nullptr, reinterpret_cast<jobject>(&g_surface[0]),
      reinterpret_cast<jobject>(&g_surface[1]), 2, 0, js(g_files), js(g_libs), a.frames,
      a.interval, a.warmup, a.measure, 100, a.depthcheck, a.profile, a.audio, 8, a.stretch, js(a.image),
      js(a.romfs), js("save"), js(a.input), js(a.fault), a.quiet, a.skip, a.counter, a.place,
      a.lever, a.native, js(a.state), a.gyro, a.gyrosens, a.gyroinvert, js(a.apk_romfs),
      js(a.source_dir), js(a.shared_save), js(a.game_romfs), js(a.language), a.interpolate, a.stop_frame,
      a.pica_stop_frame);
  return g_run;
}

// Input.java's stick clicks (0 L3, 1 R3) and pad, and Main.java's note poll.
void thumb(int which, bool down) {
  Java_dev_msr_app_Input_thumb(&g_env, nullptr, which, jboolean(down));
}
void pad(int bits) { Java_dev_msr_app_Input_pad(&g_env, nullptr, bits); }
void stick(float x, float y) { Java_dev_msr_app_Input_stick(&g_env, nullptr, x, y); }
void touch_input(bool down, float x, float y) {
  Java_dev_msr_app_Input_touch(&g_env, nullptr, jboolean(down), x, y);
}
void mark_input() { Java_dev_msr_app_Input_mark(&g_env, nullptr); }
void counter_input() { Java_dev_msr_app_Input_counter(&g_env, nullptr); }
void lost_input() { Java_dev_msr_app_Input_lost(&g_env, nullptr); }
const char* note(jlong id = g_run) {
  return reinterpret_cast<const char*>(Java_dev_msr_app_Main_note(&g_env, nullptr, id));
}
// L3 and R3 pressed together (L3 first), then released.
void chord() {
  thumb(0, true);
  thumb(1, true);
  usleep(100000); // held: a held chord does not repeat
  thumb(1, false);
  thumb(0, false);
}
// A state as the fake guest and the fake session write one, at frame k, in <files>/states/<name>.
void put_state(const char* name, uint32_t k) {
  char d[1300], f[1400], t[64];
  snprintf(d, sizeof d, "%s/states", g_files);
  mkdir(d, 0700);
  snprintf(d, sizeof d, "%s/states/%s", g_files, name);
  mkdir(d, 0700);
  snprintf(f, sizeof f, "%s/fake.txt", d);
  snprintf(t, sizeof t, "fake state %u\n", k);
  put_file(f, t);
  snprintf(f, sizeof f, "%s/renderer.bin", d);
  snprintf(t, sizeof t, "fake renderer %u\n", k);
  put_file(f, t);
}

// The guest's pid from the app's "guest started" line; -1 when it has none.
int guest_pid(int from) {
  const char* l = fake::log_wait("guest started:", 0, from);
  const char* p = l != nullptr ? strstr(l, " pid ") : nullptr;
  return p != nullptr ? atoi(p + 5) : -1;
}

void stop(jlong id = g_run) { Java_dev_msr_app_Main_stop(nullptr, nullptr, id); }
const char* ended(jlong id = g_run) {
  return reinterpret_cast<const char*>(Java_dev_msr_app_Main_ended(&g_env, nullptr, id));
}
bool running(jlong id = g_run) {
  return Java_dev_msr_app_Main_running(nullptr, nullptr, id) != 0;
}
void pause_run(jlong id = g_run) { Java_dev_msr_app_Main_pause(nullptr, nullptr, id); }
void resume(jlong id = g_run) {
  Java_dev_msr_app_Main_resume(&g_env, nullptr, id, reinterpret_cast<jobject>(&g_surface[0]),
                               reinterpret_cast<jobject>(&g_surface[1]));
}
double seconds_since(const struct timespec& t0) {
  struct timespec t1;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  return double(t1.tv_sec - t0.tv_sec) + double(t1.tv_nsec - t0.tv_nsec) / 1e9;
}

// Nothing a run makes is left after stop.
void check_released(const char* when) {
  char what[200];
  snprintf(what, sizeof what, "%s: windows %d, EGL surfaces %d, contexts %d, sessions %d, streams %d",
           when, fake::windows_live(), fake::egl_surfaces_live(), fake::egl_contexts_live(),
           fake::sessions_live(), fake::streams_open());
  check(fake::windows_live() == 0 && fake::egl_surfaces_live() == 0 &&
            fake::egl_contexts_live() == 0 && fake::sessions_live() == 0 &&
            fake::streams_open() == 0,
        what);
}

// No child of this process is left (the app's render thread runs in it, so its guest is ours).
bool reaped(int pid) {
  int status;
  return pid > 0 && waitpid(pid, &status, WNOHANG) == -1 && errno == ECHILD;
}

// the whole content of a file (at most 4095 bytes), "" when it cannot be read.
// screen's MEASURE compositor line: the pictures shown, composed on the GPU,
// by the display, not known, more than once, not read; later than queued; per cause (a)-(e) the
// count and p50 / p95; undecided; `missing` the times not supported. False without the line.
struct Compositor {
  unsigned shown = 0, gpu = 0, device = 0, unknown = 0, again = 0, failed = 0, later = 0,
           cause[6] = {}, undecided = 0;
  double p50[6] = {}, p95[6] = {};
  char missing[200] = "";
};
bool compositor_line(const char* screen, Compositor* c) {
  char prefix[80];
  snprintf(prefix, sizeof prefix, "MEASURE compositor, %s: ", screen);
  const char* l = fake::log_wait(prefix, 0);
  if (l == nullptr) return false;
  int at = 0;
  if (sscanf(l + strlen(prefix), "%u new pictures shown: composed on the GPU %u, by the display "
             "%u, not known %u, composed more than once %u, times not read %u; later than queued "
             "%u: %n", &c->shown, &c->gpu, &c->device, &c->unknown, &c->again, &c->failed,
             &c->later, &at) != 7 || at == 0)
    return false;
  const char* r = l + strlen(prefix) + at;
  for (int k = 1; k <= 5; ++k) {
    const char* n = strstr(r, " (ms p50 ");
    if (n == nullptr) return false;
    while (n > r && n[-1] != ' ') --n; // the count before " (ms"
    int used = 0;
    if (sscanf(n, "%u (ms p50 %lf p95 %lf); %n", &c->cause[k], &c->p50[k], &c->p95[k], &used) !=
            3 || used == 0)
      return false;
    r = n + used;
  }
  return sscanf(r, "undecided (a time not known) %u; times not supported: %199[^\n]",
                &c->undecided, c->missing) == 2;
}
// screen's MEASURE phase line: the pictures counted, the offset's tenths
// (offset[k + 30] for k in -30..39), below and above, the presentation time's tenths and undecided,
// the early ones after a late / not late / undecided, the pairs. False without the line.
struct Phase {
  unsigned n = 0, offset[70] = {}, below = 0, above = 0, phase[10] = {}, undecided = 0,
           after_late = 0, after_not_late = 0, early_undecided = 0, late_early = 0,
           early_late = 0;
};
bool phase_line(const char* screen, Phase* f) {
  char prefix[80];
  snprintf(prefix, sizeof prefix, "MEASURE phase, %s: ", screen);
  const char* l = fake::log_wait(prefix, 0);
  if (l == nullptr) return false;
  const char* r = l + strlen(prefix);
  int at = 0;
  if (sscanf(r, "%u queued pictures shown; present - queued refresh in tenths of a period "
             "[k/10, (k+1)/10): %n", &f->n, &at) != 1 || at == 0)
    return false;
  r += at;
  if (strncmp(r, "none", 4) == 0) {
    r += 4;
  } else {
    for (;;) {
      double k = 0;
      unsigned v = 0;
      int used = 0;
      if (sscanf(r, "%lf: %u%n", &k, &v, &used) != 2 || used == 0) return false;
      const int b = int(lround(k * 10)) + 30;
      if (b < 0 || b >= 70) return false;
      f->offset[b] = v;
      r += used;
      if (strncmp(r, ", ", 2) != 0) break;
      r += 2;
    }
  }
  at = 0;
  if (sscanf(r, " (below -3.0: %u, from +4.0: %u); presentation time given - the last present at "
             "or before it, in tenths of a period: %n", &f->below, &f->above, &at) != 2 || at == 0)
    return false;
  r += at;
  for (int k = 0; k < 10; ++k) {
    int d = -1, used = 0;
    if (sscanf(r, "0.%d: %u%n", &d, &f->phase[k], &used) != 2 || d != k || used == 0) return false;
    r += used;
    if (k < 9) {
      if (strncmp(r, ", ", 2) != 0) return false;
      r += 2;
    }
  }
  return sscanf(r, ", undecided %u; earlier than queued: after a late picture %u, after one not "
                "late %u, undecided %u; pairs: late then early %u, early then late %u",
                &f->undecided, &f->after_late, &f->after_not_late, &f->early_undecided,
                &f->late_early, &f->early_late) == 6;
}
const char* slurp(const char* path) {
  static char buf[4096];
  buf[0] = 0;
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return buf;
  const ssize_t n = read(fd, buf, sizeof buf - 1);
  buf[n > 0 ? n : 0] = 0;
  close(fd);
  return buf;
}
// The names of the recordings in <files>/recordings, sorted, joined by '|'.
const char* recordings() {
  static char out[2048];
  static char names[32][256];
  char dir[1300];
  snprintf(dir, sizeof dir, "%s/recordings", g_files);
  int n = 0;
  if (DIR* d = opendir(dir)) {
    while (struct dirent* e = readdir(d))
      if (e->d_name[0] != '.' && n < 32) snprintf(names[n++], sizeof names[0], "%s", e->d_name);
    closedir(d);
  }
  qsort(names, size_t(n), sizeof names[0],
        [](const void* x, const void* y) { return strcmp((const char*)x, (const char*)y); });
  out[0] = 0;
  for (int i = 0; i < n; ++i) {
    strncat(out, names[i], sizeof out - strlen(out) - 1);
    strncat(out, "|", sizeof out - strlen(out) - 1);
  }
  return out;
}
// the end logs in <files>/logs (app/jni/end_log.h names: yyyymmdd-hhmmss.txt):
// their count, and the newest's path in `newest` ("" when there is none).
int end_logs(char* newest, size_t size) {
  char dir[1300];
  snprintf(dir, sizeof dir, "%s/logs", g_files);
  newest[0] = '\0';
  int n = 0;
  char best[256] = "";
  if (DIR* d = opendir(dir)) {
    while (struct dirent* e = readdir(d)) {
      const char* m = e->d_name;
      if (strlen(m) < 19 || strcmp(m + strlen(m) - 4, ".txt") != 0 || m[8] != '-') continue;
      ++n;
      if (strcmp(m, best) > 0) snprintf(best, sizeof best, "%s", m);
    }
    closedir(d);
  }
  if (n > 0) snprintf(newest, size, "%s/%s", dir, best);
  return n;
}
// The end log a FAIL run left: exactly one, holding the end of the guest's log (its `guest_line`)
// and the app's END line (with `ended_part`), and logcat names it.
void check_end_log(const char* guest_line, const char* ended_part, const char* what) {
// finish logs the END line before it writes the end log: wait for the log's own line, or a
// case that reads right after END races the write (quiet failed so, 1 run in 20).
  fake::log_wait("end log: ", 5000);
  char path[1400], msg[300];
  const int n = end_logs(path, sizeof path);
  const char* text = n == 1 ? slurp(path) : "";
  const char* sep = strstr(text, "--- the app's END line ---\nEND FAIL: ");
  snprintf(msg, sizeof msg, "%s: not one end log with the guest's line, the END line and \"%s\" (%d logs)",
           what, ended_part, n);
  check(n == 1 && strstr(text, guest_line) != nullptr && sep != nullptr && strstr(sep, ended_part) != nullptr, msg);
  char line[1500];
  snprintf(line, sizeof line, "end log: %s", path);
  snprintf(msg, sizeof msg, "%s: logcat does not name the end log", what);
  check(n == 1 && fake::log_lines(line) == 1, msg);
}
void put_file(const char* path, const char* text) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd >= 0) {
    if (write(fd, text, strlen(text)) < 0) {
    }
    close(fd);
  }
}

// The guest's audio wait mark as the app last set it (boundary.h Control's
// audio_high_water, offset 0x2cc of the boundary file); 0 when it cannot be read.
uint32_t high_water() {
  char path[1300];
  snprintf(path, sizeof path, "%s/boundary.bin", g_files);
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  uint32_t v = 0;
  if (fd >= 0) {
    if (pread(fd, &v, sizeof v, 0x2cc) != ssize_t(sizeof v)) v = 0;
    close(fd);
  }
  return v;
}
// The sink's player: pulls 5 ms of the stream every 5 ms while it is started (15 ms when fast).
volatile bool g_playing = false, g_fast = false; // fast: 15 ms every 5 ms
void* player(void*) {
  int16_t out[2 * 720];
  while (g_playing) {
    if (AAudioStream* s = fake::stream_last()) fake::pull(s, out, g_fast ? 720 : 240);
    usleep(5000);
  }
  return nullptr;
}
// The "N" of the line "... with N of 32 frames in the ring ..." (-1 when there is none).
int ring_at_start(const char* line) {
  const char* p = line != nullptr ? strstr(line, " with ") : nullptr;
  return p != nullptr ? atoi(p + 6) : -1;
}

// The blit's uniforms as present sets them (fake::blit_draws, blit.h): every draw is the top's
// (texture tx x ty on its 640x384 place, reduce rt) or the bottom's (bx x by on its 640x480,
// reduce 0), each screen drawn at least once. 's claim: reduce is 1 only for the 2x top.
bool blits_are(int tx, int ty, int rt, int bx, int by) {
  const int top = fake::blit_draws(tx, ty, 640, 384, rt), bottom = fake::blit_draws(bx, by, 640, 480, 0);
  return top > 0 && bottom > 0 && top + bottom == fake::blit_draws(-1, -1, -1, -1, -1);
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    printf("usage: t_app <case> <scratch dir> <fake guest>\n");
    return 2;
  }
  g_case = argv[1];
  char dir[1024], link[1300];
  snprintf(dir, sizeof dir, "%s/%s", argv[2], g_case);
  snprintf(g_files, sizeof g_files, "%s/files", dir);
  snprintf(g_libs, sizeof g_libs, "%s/libs", dir);
  mkdir(dir, 0700);
  mkdir(g_files, 0700);
  mkdir(g_libs, 0700);
  snprintf(link, sizeof link, "%s/libguest.so", g_libs);
  unlink(link);
  char guest[4096];
  if (realpath(argv[3], guest) == nullptr ||
      (strcmp(g_case, "spawn-fails") != 0 && symlink(guest, link) != 0)) {
    printf("FAIL %s: cannot link the fake guest\n", g_case);
    return 1;
  }

  if (strcmp(g_case, "normal") == 0) {
    start(Args());
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read 5, published 5,", 35) == 0,
          "the run did not end ok with 5 frames read");
    check(end != nullptr && strstr(end, "guest exit 4;") != nullptr, "the guest did not exit 4");
    check(fake::frames_replayed() == 5, "not 5 frames replayed");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    check(fake::streams_open() == 0, "a stream is left open");
    char newest[1400];
    check(end_logs(newest, sizeof newest) == 0 && fake::log_wait("end log: ", 0) == nullptr,
          "a run that ended ok left an end log");
  } else if (strcmp(g_case, "lever") == 0) {
// --ei lever <mask>: the renderer's bits (pipeline::kRendererLevers: bits 0, 5 and 6) are
// kept from the guest; the other bits are passed on as the guest's --lever, and none not at
// all; the app's line names the whole mask.
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    const int masks[9] = {0, 5, 1, 16, 24, 25, 32, 56, 88};
    const char* const guest[9] = {nullptr, "4", nullptr, "16", "24", "24", nullptr, "24", "24"};
    const uint32_t renderer[9] = {0, 1, 1, 0, 0, 1, 32, 32, 64};
    int starts = 0, stops = 0;
    bool queue_set = false;
    for (int i = 0; i < 9; ++i) {
      int from = 0;
      while (fake::log_line(from) != nullptr) ++from;
      Args a;
      a.lever = masks[i];
      start(a);
      char want[64];
      snprintf(want, sizeof want, ", lever %d", masks[i]);
      const char* g = fake::log_wait("guest started:", 5000, from);
      check(g != nullptr && strstr(g, want) != nullptr, "the guest started line does not name the mask");
      check(fake::log_wait("END ok: frames read 5,", 5000, from) != nullptr, "the run did not end ok");
      stop();
      check(reaped(guest_pid(from)), "the guest was not reaped");
      const char* text = slurp(log);
      char line[64];
      snprintf(line, sizeof line, "fake guest: lever %s\n", guest[i] != nullptr ? guest[i] : "");
      if (guest[i] == nullptr)
        check(strstr(text, "fake guest: lever") == nullptr, "--ei lever 0, 1 or 32 passed --lever on");
      else
        check(strstr(text, line) != nullptr, "the guest's --lever is not the mask without the renderer's bits");
      check(pipeline::levers == renderer[i],
            "the renderer's levers are not bits 0, 5 and 6 of the mask");
// without bit 5 (the linked programs, the default) the run has a pair thread
// (pairlink.h) and the pair queue, both gone at its end; with it (separable) neither.
      int s = 0, e = 0;
      fake::pair_thread(&s, &e, &queue_set);
      const int want_starts = starts + ((masks[i] & 32) == 0 ? 1 : 0);
      check(s == want_starts && e == want_starts && !queue_set,
            "the pair thread is not started for a mask without bit 5, or not stopped at the run's end");
      starts = s, stops = e;
    }
    check(starts == 7 && stops == 7, "not seven runs with a pair thread (every mask but 32 and 56)");
  } else if (strcmp(g_case, "exit") == 0) {
    Args a;
    a.image = "exit";
    start(a);
    check(fake::log_wait("FAIL the guest ended without a word, exit 2", 5000) != nullptr,
          "no line names the guest's end");
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0, "the run did not end FAIL");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    check(fake::streams_open() == 0, "a stream is left open");
    check_end_log("fake guest: exit, 5 frames\n", "ended: the guest exited without a word", "exit");
  } else if (strcmp(g_case, "restart") == 0) {
    int at = -1;
    for (int run = 0; run < 2; ++run) {
      Args a;
      a.image = "slow"; // 20 frames, 3 s: time for an error of the stream during the run
      a.frames = 20;
      const int from = fake::log_count();
      start(a);
      check(fake::log_wait("first frame shown", 5000, from) != nullptr, "no first frame");
      check(running(), "running() is false during the run");
      check(fake::fire_error(fake::stream_last()), "the error callback was refused");
      check(fake::log_wait("AUDIO reopened after an error", 2000, at + 1, &at) != nullptr,
            "the stream was not reopened after its error");
      const char* end = fake::log_wait("END ", 10000, from);
      check(end != nullptr && strncmp(end, "END ok: frames read 20, published 20,", 37) == 0,
            run == 0 ? "the first run did not end ok" : "the second run did not end ok");
      check(end != nullptr && strstr(end, "reopened 1;") != nullptr,
            "the END line's reopen count is not this run's 1");
      for (int i = 0; i < 100 && running(); ++i) usleep(10000);
      check(!running(), "running() is still true after the END line");
      check(reaped(guest_pid(from)), "the guest was not reaped");
      stop();
      check_released(run == 0 ? "after the first stop()" : "after the second stop()");
    }
    check(fake::log_lines("guest started:") == 2, "not two guests started");
  } else if (strcmp(g_case, "activity-end") == 0) {
    Args a;
    a.image = "slow";
    a.frames = 1000;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    stop();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const double s = double(t1.tv_sec - t0.tv_sec) + double(t1.tv_nsec - t0.tv_nsec) / 1e9;
    const char* end = fake::log_wait("END ", 0);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0 &&
              strstr(end, "ended: the activity ended") != nullptr,
          "the run did not end by name when the activity ended");
    check(end != nullptr && strstr(end, "guest exit 5;") != nullptr,
          "the guest did not end on the app's stop request (exit 5)");
    check(s < 2.0, "stop() took 2 s or more");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    check_released("after stop()");
  } else if (strcmp(g_case, "pause") == 0 || strcmp(g_case, "pause-changed") == 0) {
    const bool changed_rule = strcmp(g_case, "pause-changed") == 0;
    Args a;
    if (changed_rule) a.skip = 4, fake::screen_change_every(1000);
    a.image = "slow";
    a.frames = 20;
    a.quiet = 400;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pause_run();
    check(seconds_since(t0) < 0.5, "pause() took 0.5 s or more");
    check(fake::egl_surfaces_live() == 0 && fake::windows_live() == 0,
          "pause() left a window or a window surface");
    check(fake::log_wait("PAUSE after frame ", 1000) != nullptr, "the run did not pause");
    check(fake::log_wait("AUDIO requestPause", 1000) != nullptr && fake::pauses() == 1,
          "the sink was not paused");
    const int replayed = fake::frames_replayed();
    usleep(800000);
    check(fake::frames_replayed() - replayed <= 1, "frames were read during the pause");
    int status;
    check(waitpid(guest_pid(0), &status, WNOHANG) == 0, "the guest did not live through the pause");
    resume();
    check(fake::egl_surfaces_live() == 2 && fake::windows_live() == 2,
          "resume() did not make two windows and surfaces");
    check(fake::log_wait("RESUME after ", 1000) != nullptr, "the run did not resume");
// the stream starts again once the ring is filled; the fake guest makes no sound,
// so after the fill's 500 ms cap.
    check(fake::log_wait("AUDIO after the pause: the stream starts", 2000) != nullptr &&
              fake::log_wait("AUDIO requestStart after the pause", 100) != nullptr,
          "the stream did not start again after the resume");
    const char* end = fake::log_wait("END ", 10000);
    check(end != nullptr && strncmp(end, "END ok: frames read 20, published 20,", 37) == 0,
          "the run did not end ok with 20 frames read after the pause");
    check(end != nullptr && strstr(end, "paused 1 times for ") != nullptr,
          "the END line does not give the pause");
    if (changed_rule) // the first frame, and the first after the resume on the new surfaces
      check(fake::swaps() == 4, "not exactly the first frame and the first after the resume shown");
    check(fake::log_lines("FAIL") == 0, "a FAIL line");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "pause-quiet") == 0) {
// a wait for a frame that began before the pause starts again after it. The
// guest publishes 2 frames, then nothing; the pause comes 300 ms into the wait and lasts 2 s,
// longer than quiet (1500 ms): the quiet end comes 1.5 s after the resume, not at once.
    Args a;
    a.image = "quiet";
    a.quiet = 1500;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(300000);
    pause_run();
    usleep(2000000);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    resume();
    check(fake::log_wait("FAIL the guest has published no frame for ", 5000) != nullptr,
          "no line names the quiet guest");
    const double s = seconds_since(t0);
    check(s >= 1.2, "the quiet end came less than 1.2 s after the resume: the pause was counted");
    check(fake::log_wait("END ", 5000) != nullptr, "no END line");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "pause-stop") == 0) {
    Args a;
    a.image = "slow";
    a.frames = 1000;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000) != nullptr, "the run did not pause");
    usleep(300000);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    stop();
    check(seconds_since(t0) < 2.0, "stop() of a paused run took 2 s or more");
    const char* end = fake::log_wait("END ", 0);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0 &&
              strstr(end, "unread)") != nullptr &&
              strstr(end, "ended: the activity ended") != nullptr &&
              strstr(end, "guest exit 5;") != nullptr,
          "the paused run did not end ok by name, with its unread frames counted");
    check(fake::log_lines("FAIL") == 0, "a FAIL line at a normal exit after a pause");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    check_released("after stop()");
  } else if (strcmp(g_case, "pause-early") == 0) {
// A pause and a resume while the run is still starting (its depth check, 16 x 20 ms): the
// render thread makes no surface on a window pause has released (fake::egl_misuse).
    fake::depth_check_ms(20);
    Args a;
    a.depthcheck = 1;
    start(a);
    pause_run();
    usleep(100000);
    resume();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read 5, published 5,", 35) == 0,
          "the run did not end ok after a pause during its start");
    check(fake::egl_surfaces_live() == 2 && fake::windows_live() == 2,
          "not two windows and surfaces after the resume");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "takeover") == 0) {
// a new activity's start while the last one's run goes on (its onDestroy
// comes later): the last run ends by name and is released, the new one runs, and the last
// activity's pause, resume and stop change nothing of it.
    Args a;
    a.image = "slow";
    a.frames = 1000;
    const uint64_t first = start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    Args b;
    b.image = "slow";
    b.frames = 20;
    const int from = fake::log_count();
    const uint64_t second = start(b);
    check(second != 0 && second != first, "the second start() gave no new run");
    int at = -1;
    const char* end = fake::log_wait("END ", 0, from, &at);
    check(end != nullptr && strstr(end, "ended: a newer activity started a run") != nullptr,
          "the first run did not end by name when the second started");
    check(reaped(guest_pid(0)), "the first run's guest was not reaped");
    check(fake::log_wait("first frame shown", 5000, from) != nullptr, "the second run shows nothing");
    pause_run(first);
    resume(first);
    stop(first);
    check(running(second) && fake::egl_surfaces_live() == 2 && fake::windows_live() == 2,
          "the first activity's pause, resume or stop touched the second run");
    const char* end2 = fake::log_wait("END ", 10000, at + 1);
    check(end2 != nullptr && strncmp(end2, "END ok: frames read 20, published 20,", 37) == 0,
          "the second run did not end ok");
    stop(second);
    check_released("after the second stop()");
    check(fake::log_lines("guest started:") == 2, "not two guests started");
  } else if (strcmp(g_case, "takeover-paused") == 0) {
    Args a;
    a.image = "slow";
    a.frames = 1000;
    const uint64_t first = start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    pause_run(first);
    check(fake::log_wait("PAUSE after frame ", 1000) != nullptr, "the first run did not pause");
    Args b;
    b.frames = 5;
    const int from = fake::log_count();
    const uint64_t second = start(b);
    check(fake::log_wait("first frame shown", 5000, from) != nullptr,
          "the second run shows nothing: it started paused");
    const char* end = fake::log_wait("END ok: frames read 5, published 5,", 5000, from);
    check(end != nullptr && strstr(end, "paused 0 times") != nullptr,
          "the second run did not end ok without a pause");
    stop(first);
    stop(second);
    check_released("after both stop()s");
  } else if (strcmp(g_case, "stop-in-startup") == 0) {
    fake::depth_check_ms(20); // 16 parts: 320 ms of start-up
    Args a;
    a.depthcheck = 1;
    start(a);
    usleep(100000);
    stop();
    check(fake::log_lines("guest started:") == 0, "a guest was started for a run already ended");
    check(fake::log_lines("the run ended before its guest was started") == 1,
          "no line says the run ended before its guest");
    const char* end = fake::log_wait("END ", 0);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 &&
              strstr(end, "ended: the activity ended") != nullptr,
          "the run did not end by name");
    check_released("after stop()");
  } else if (strcmp(g_case, "present-newest") == 0 || strcmp(g_case, "present-all") == 0 ||
             strcmp(g_case, "present-cap") == 0) {
    const bool behind = strcmp(g_case, "present-all") != 0;
    if (strcmp(g_case, "present-cap") == 0) fake::frame_ms(10);
    Args a;
    a.frames = behind ? 60 : 12;
    a.image = behind ? "frames" : "slow";
    if (strcmp(g_case, "present-newest") == 0) fake::swap_ms(25);
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    char want[64];
    snprintf(want, sizeof want, "END ok: frames read %d, published %d,", a.frames, a.frames);
    check(end != nullptr && strncmp(end, want, strlen(want)) == 0, "the run did not end ok with every frame read");
    check(fake::frames_replayed() == a.frames, "not every frame replayed");
    check(fake::frames_at_last_swap() == a.frames, "the last frame was not the one shown last");
    char line[200];
    const int shown = fake::swaps() / 2, skipped = a.frames - shown;
    printf("%s: %d frames, %d swaps, at most %d frames per present\n", g_case, a.frames,
           fake::swaps(), fake::most_frames_per_present());
    snprintf(line, sizeof line, "not shown, a newer frame ready: %d;", skipped);
    check(end != nullptr && strstr(end, line) != nullptr, "the END line's count of frames not shown is not frames - presents");
    if (behind) {
      check(skipped > a.frames / 2, "the app behind real time presented more than half its frames");
      check(fake::most_frames_per_present() <= 4, "more than 3 frames in a row went unshown");
      if (strcmp(g_case, "present-cap") == 0)
        check(fake::most_frames_per_present() == 4, "the cap of 3 frames unshown was not reached");
    } else {
      check(skipped == 0, "a frame was not shown though the app was ahead");
    }
  } else if (strcmp(g_case, "skip-rules") == 0) {
    struct C { int rule; uint32_t newer, in_row; bool skip; bool changed = true; };
    const C cases[] = {
// 0 newest: any newer frame, at most 3 in a row
        {0, 0, 0, false}, {0, 1, 0, true}, {0, 3, 2, true}, {0, 1, 3, false}, {0, 2, 3, false},
// rule 0 does not look at whether the screens changed
        {0, 0, 0, false, false}, {0, 1, 0, true, false},
// 4 changed: an unchanged frame never shown; a changed one only behind two or more newer
// frames, at most 1 in a row
        {4, 0, 0, true, false}, {4, 0, 1, true, false}, {4, 0, 3, true, false},
        {4, 1, 0, true, false}, {4, 2, 1, true, false},
        {4, 0, 0, false}, {4, 1, 0, false}, {4, 2, 0, true}, {4, 3, 0, true}, {4, 2, 1, false},
        {4, 3, 1, false}, {4, 3, 2, false}, {4, 2, 3, false},
    };
    int n = 0;
    for (const C& c : cases) {
      ++n;
      if (skip_present(c.rule, c.newer, c.in_row, c.changed) == c.skip) continue;
      char what[160];
      snprintf(what, sizeof what, "rule %d, %u newer, %u in a row, %s: %s", c.rule, c.newer,
               c.in_row, c.changed ? "changed" : "unchanged", c.skip ? "shown" : "skipped");
      check(false, what);
    }
    check(!skip_present(4, 2, 0, true, true), "held an overdue new picture");
    check(skip_present(4, 2, 0, false, true), "repeated an overdue unchanged picture");
    check(skip_present(0, 2, 0, true, true), "overdue changed the newest rule");
    printf("skip-rules: %d cases\n", n);
  } else if (strcmp(g_case, "wake-ring") == 0) {
    Args a;
    a.image = "sound";
    a.frames = 1000;
    a.quiet = 3000;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(300000);
    check(high_water() == 8, "the mark is not the app's 8 before the pause");
    int at = 0;
// 0: a second pause at once after the resume (in the fill or the drain); 1: the ring kept
// full until the 3 s cap; 2: the player drains the ring for 300 ms after the stream starts,
// so the guard ends on recovery
    for (int pass = 0; pass < 3; ++pass) {
      pause_run();
      check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
      const int paused_at = at;
      usleep(300000);
      resume();
      check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
      check(high_water() == 32, "the mark is not the ring's size after the resume");
// the stream stays paused until the fill is done: no start from the pause to the resume
      bool started_early = false;
      for (int i = paused_at; i <= at; ++i)
        started_early |= strncmp(fake::log_line(i), "AUDIO requestStart", 18) == 0;
      check(!started_early, "the stream was started at the resume, before the ring was filled");
      if (pass == 0) continue;
      const char* s = fake::log_wait("AUDIO after the pause: the stream starts", 2000, at, &at);
      const int starts = fake::log_lines("AUDIO after the pause: the stream starts");
      char what[300];
      snprintf(what, sizeof what, "the stream did not start with 20 frames in the ring: %s",
               s != nullptr ? s : "(no line)");
      check(ring_at_start(s) >= 20, what);
      if (pass == 2) g_fast = true, usleep(300000), g_fast = false;
      const char* n = fake::log_wait("AUDIO after the pause: back to normal", 3500, at, &at);
      check(n != nullptr, "the wake did not end within 3 s");
      if (pass == 2) {
        check(n != nullptr && atoi(strstr(n, "normal ") + 7) < 2900,
              "the guard did not end on recovery");
        check(fake::log_lines("AUDIO after the pause: the cushion is gone") >= 1, "no guard phase");
      }
      usleep(50000);
      check(high_water() == 8, "the app's mark did not come back after the wake");
      check(fake::log_lines("AUDIO after the pause: the stream starts") == starts,
            "the stream started twice for one fill");
    }
    g_playing = false; // before stop: the fake refuses a pull from a closed stream
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    if (end != nullptr) {
      unsigned rd = 0, pub = 1;
      sscanf(end, "END ok: frames read %u, published %u", &rd, &pub);
      check(rd == pub, "frames read differ from frames published");
    }
    check(reaped(guest_pid(0)), "the guest was not reaped");
  } else if (strcmp(g_case, "wake-held") == 0) {
    fake::frame_timestamps(1);
    Args a;
    a.image = "sound";
    a.frames = 1000;
    a.quiet = 3000;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(300000);
// No wake: the display holds its pictures, the presents go on (the rule is the wake's).
    int s0 = fake::swaps();
    fake::display_hold(300);
    usleep(250000);
    check(fake::swaps() - s0 >= 8, "outside a wake the presents stopped for a held display");
    usleep(200000);
    int at = 0;
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    fake::display_hold(600);
    usleep(150000); // the first frame on the new surfaces, and one more on each at most
    const int h0 = fake::swaps(), f0 = fake::frames_replayed();
    usleep(350000);
    char what[200];
    snprintf(what, sizeof what, "%d swaps into a display holding two pictures", fake::swaps() - h0);
    check(fake::swaps() == h0, what);
    check(fake::frames_replayed() - f0 >= 10, "the frames were not replayed while the display held");
    usleep(400000); // the hold is over: the newer frame is shown, the older one never
    check(fake::swaps() - h0 >= 8, "the presents did not come back after the hold");
// The sound recovers early (the player drains fast, as wake-ring's pass 2): the rule stays
// until the 3 s line all the same.
    g_fast = true, usleep(300000), g_fast = false;
    const char* early = fake::log_wait("AUDIO after the pause: back to normal", 1500, at);
    check(early != nullptr && atoi(strstr(early, "normal ") + 7) < 2500,
          "the sound's phases did not end before 2.5 s");
    fake::display_hold(400);
    usleep(150000);
    const int h1 = fake::swaps();
    usleep(200000);
    snprintf(what, sizeof what, "%d swaps into a held display after an early back to normal",
             fake::swaps() - h1);
    check(fake::log_lines("AUDIO after the pause: in the 3 s after the resume") == 0 &&
              fake::swaps() == h1, what);
    const char* n = fake::log_wait("AUDIO after the pause: in the 3 s after the resume", 3500, at);
    const char* held = n != nullptr ? strstr(n, "left out for the sound, ") : nullptr;
    check(held != nullptr && atoi(held + 24) >= 1, "the 3 s line counts no present left out");
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    check(reaped(guest_pid(0)), "the guest was not reaped");
  } else if (strcmp(g_case, "wake-held-lazy") == 0) {
// A display whose present times are told only after four later presents (fake::late_times, as the
// RG DS with Vulkan): after a resume the last two pictures are always pending, which is not a
// display that holds them - the presents go on, or their times would never come.
    fake::frame_timestamps(1);
    fake::late_times(4);
    Args a;
    a.image = "sound";
    a.frames = 1000;
    a.quiet = 3000;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    check(fake::log_lines("display clock: present times come only after later presents") == 1,
          "the run does not say its present times come late");
    usleep(300000);
    int at = 0;
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    usleep(150000);
    const int h0 = fake::swaps();
    usleep(500000);
    char what[200];
    snprintf(what, sizeof what, "only %d swaps in the half second after the resume",
             fake::swaps() - h0);
    check(fake::swaps() - h0 >= 16, what);
    const char* n = fake::log_wait("AUDIO after the pause: in the 3 s after the resume", 4000, at);
    check(n != nullptr && strstr(n, " 0 while a display held its pictures") != nullptr,
          "presents were held back for times not told yet");
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    check(reaped(guest_pid(0)), "the guest was not reaped");
  } else if (strcmp(g_case, "wake-nice") == 0) {
    Args a;
    a.image = "sound";
    a.frames = 1000;
    a.quiet = 3000;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(300000);
    static int who[256], value[256];
    check(fake::nice_calls(who, value, 256) == 0, "a nice value was set before any pause");
    int at = 0;
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    check(fake::log_wait("WAKE nice -16", 1000, at) != nullptr, "no WAKE nice -16 line");
    const int guest = guest_pid(0);
    int n = fake::nice_calls(who, value, 256);
    bool guest_raised = false, render_raised = false;
    int render = -1;
    for (int i = 0; i < n; ++i) {
      if (value[i] != -16) continue;
      char task[64];
      snprintf(task, sizeof task, "/proc/self/task/%d", who[i]);
      if (who[i] == guest) guest_raised = true;
      else if (access(task, F_OK) == 0) render_raised = true, render = who[i];
    }
    check(guest_raised, "the guest's main thread was not set to -16 at the resume");
    check(render_raised, "no thread of the app was set to -16 at the resume");
// The sound recovers early (the player drains fast, as wake-ring's pass 2): still -16 until
// the 3 s line, then the old values.
    usleep(300000);
    g_fast = true, usleep(300000), g_fast = false;
    const char* back = fake::log_wait("AUDIO after the pause: back to normal", 1500, at, &at);
    check(back != nullptr && atoi(strstr(back, "normal ") + 7) < 2500,
          "the sound's phases did not end before 2.5 s");
    usleep(100000);
    bool restored_early = false;
    n = fake::nice_calls(who, value, 256);
    for (int i = 0; i < n; ++i) restored_early |= value[i] == 0;
    check(!restored_early, "the nice values came back before the 3 s line");
    check(fake::log_wait("AUDIO after the pause: in the 3 s after the resume", 3500, at, &at) !=
              nullptr, "no 3 s line");
    usleep(50000);
    n = fake::nice_calls(who, value, 256);
    bool guest_back = false, render_back = false;
    for (int i = 0; i < n; ++i) {
      if (value[i] != 0) continue;
      if (who[i] == guest) guest_back = true;
      if (who[i] == render) render_back = true;
    }
    check(guest_back && render_back, "the nice values did not come back after the wake");
    const char* w = fake::log_wait("WAKE nice 0", 0);
    check(w != nullptr, "no WAKE nice 0 line after the wake");
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    check(reaped(guest_pid(0)), "the guest was not reaped");
  } else if (strcmp(g_case, "wake-held-screen") == 0 || strcmp(g_case, "wake-held-late") == 0) {
// wake-held-screen - a display that holds only one screen's pictures, first the top's, then
// the bottom's, stops the presents all the same; wake-held-late - a display that shows every
// other frame 16 refreshes late (its newest frame pending, the one before it shown) is not one
// that holds its pictures: the presents go on.
    const bool late = strcmp(g_case, "wake-held-late") == 0;
    fake::frame_timestamps(1);
    Args a;
    a.image = "sound";
    a.frames = 1000;
    a.quiet = 3000;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(300000);
    int at = 0;
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    char what[200];
    if (late) {
      usleep(200000);
      fake::frame_timestamps(3);
      usleep(100000);
      const int h = fake::swaps();
      usleep(400000);
      snprintf(what, sizeof what, "%d swaps in 400 ms of a wake where only every other frame is "
               "shown late", fake::swaps() - h);
      check(fake::swaps() - h >= 16, what); // about 40 here; 4 when the newest alone decides
      fake::frame_timestamps(1);
    } else {
      for (int i = 0; i < 2; ++i) {
        fake::display_hold_screen(&g_surface[i], 500);
        usleep(150000); // two frames swapped into the held screen
        const int h = fake::swaps(), f = fake::frames_replayed();
        usleep(250000);
        snprintf(what, sizeof what, "%d swaps while only the %s screen's display held its pictures",
                 fake::swaps() - h, i == 0 ? "top" : "bottom");
        check(fake::swaps() == h, what);
        check(fake::frames_replayed() - f >= 8, "the frames were not replayed while one screen held");
        usleep(300000); // the hold is over
        check(fake::swaps() - h >= 8, "the presents did not come back after one screen's hold");
      }
    }
    check(fake::log_lines("AUDIO after the pause: in the 3 s after the resume") == 0,
          "the checks ran past the 3 s line");
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    check(reaped(guest_pid(0)), "the guest was not reaped");
  } else if (strcmp(g_case, "wake-nice-values") == 0) {
// The render thread starts at -10 (as on the device) and the guest has three threads; at the
// resume all of them at -16, at the 3 s line all at -10 (the render thread's earlier value, not
// 0), and when the run ends inside a wake the render thread is back at -10.
    fake::nice_default(-10);
    Args a;
    a.image = "sound-threads";
    a.frames = 1000;
    a.quiet = 3000;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(300000);
    const int guest = guest_pid(0);
    int tasks[16], ntasks = 0;
    char dir[64];
    snprintf(dir, sizeof dir, "/proc/%d/task", guest);
    if (DIR* d = opendir(dir)) {
      while (const dirent* e = readdir(d))
        if (e->d_name[0] >= '0' && e->d_name[0] <= '9' && ntasks < 16) tasks[ntasks++] = atoi(e->d_name);
      closedir(d);
    }
    check(ntasks == 3, "the fake guest has not three threads");
    int at = 0;
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    check(fake::log_wait("WAKE nice -16", 1000, at) != nullptr, "no WAKE nice -16 line");
    static int who[256], value[256];
    int n = fake::nice_calls(who, value, 256);
    int render = -1;
    for (int i = 0; i < n; ++i) {
      char task[64];
      snprintf(task, sizeof task, "/proc/self/task/%d", who[i]);
      if (value[i] == -16 && access(task, F_OK) == 0) render = who[i];
    }
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -16,
          "the render thread is not at -16 in the wake");
    char what[200];
    for (int i = 0; i < ntasks; ++i) {
      snprintf(what, sizeof what, "guest thread %d of %d at %d in the wake, not -16", i + 1, ntasks,
               getpriority(PRIO_PROCESS, id_t(tasks[i])));
      check(getpriority(PRIO_PROCESS, id_t(tasks[i])) == -16, what);
    }
    check(fake::log_wait("AUDIO after the pause: in the 3 s after the resume", 3500, at, &at) !=
              nullptr, "no 3 s line");
    usleep(50000);
    snprintf(what, sizeof what, "the render thread at %d after the wake, not its earlier -10",
             render > 0 ? getpriority(PRIO_PROCESS, id_t(render)) : 0);
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -10, what);
    for (int i = 0; i < ntasks; ++i) {
      snprintf(what, sizeof what, "guest thread %d of %d at %d after the wake, not -10", i + 1,
               ntasks, getpriority(PRIO_PROCESS, id_t(tasks[i])));
      check(getpriority(PRIO_PROCESS, id_t(tasks[i])) == -10, what);
    }
    check(fake::log_wait("WAKE nice -10", 0) != nullptr, "no WAKE nice -10 line after the wake");
// A run that ends inside a wake: the render thread outlives it and gets -10 back.
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause again");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume again");
    check(fake::log_wait("WAKE nice -16", 1000, at) != nullptr, "no WAKE nice -16 line in the second wake");
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -16,
          "the render thread is not at -16 in the second wake");
    usleep(300000);
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    check(fake::log_lines("AUDIO after the pause: in the 3 s after the resume") == 1,
          "the run did not end inside its second wake");
    snprintf(what, sizeof what, "the render thread at %d after a run that ended in a wake, not -10",
             render > 0 ? getpriority(PRIO_PROCESS, id_t(render)) : 0);
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -10, what);
    check(reaped(guest), "the guest was not reaped");
  } else if (strcmp(g_case, "place-nice") == 0) {
    fake::nice_default(-10);
    Args a;
    a.image = "sound-threads";
    a.frames = 1000;
    a.quiet = 3000;
    a.place = 1;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    const int guest = guest_pid(0);
    static int who[256], value[256];
    int n = fake::nice_calls(who, value, 256);
    char task[64], what[200];
    snprintf(task, sizeof task, "/proc/self/task/%d", n >= 1 ? who[0] : 0);
    const int render = n >= 1 && value[0] == -16 && access(task, F_OK) == 0 ? who[0] : -1;
    check(render > 0, "the first nice value set is not -16 for a thread of the app");
    check(n >= 2 && who[1] == guest && value[1] == -16,
          "the guest's main thread was not set to -16 right after the render thread");
    check(fake::log_wait("PLACE nice -16 for the render thread (was -10) and the guest's main thread",
                         0) != nullptr, "no PLACE line");
    const char* placed = fake::log_wait("PLACE nice -16", 0);
    const char* started = fake::log_wait("guest started: ", 0);
    int ip = -1, is = -1;
    for (int i = 0; fake::log_line(i) != nullptr; ++i) {
      if (fake::log_line(i) == placed) ip = i;
      if (fake::log_line(i) == started) is = i;
    }
    check(ip >= 0 && is > ip, "the PLACE line does not come before the guest's start line");
    snprintf(what, sizeof what, "the render thread at %d in the run, not -16",
             render > 0 ? getpriority(PRIO_PROCESS, id_t(render)) : 0);
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -16, what);
    check(getpriority(PRIO_PROCESS, id_t(guest)) == -16, "the guest's main thread not at -16");
// A wake finds both at -16 already: nothing is raised, and nothing lowered after its 3 s line.
    int at = 0;
    pause_run();
    check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
    usleep(200000);
    resume();
    check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    check(fake::log_wait("AUDIO after the pause: in the 3 s after the resume", 3500, at, &at) !=
              nullptr, "no 3 s line");
    usleep(50000);
    check(fake::log_lines("WAKE nice") == 0, "a wake changed the nice values of a placed run");
    {
      static int aw[16];
      static unsigned ab[16];
      check(fake::affinity_calls(aw, ab, 16) == 0, "--ei place 1 set a core mask");
    }
    snprintf(what, sizeof what, "the render thread at %d after a wake, not -16",
             render > 0 ? getpriority(PRIO_PROCESS, id_t(render)) : 0);
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -16, what);
    check(getpriority(PRIO_PROCESS, id_t(guest)) == -16, "the guest's main thread not at -16 after a wake");
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read ", 20) == 0, "the run did not end ok");
    snprintf(what, sizeof what, "the render thread at %d after the run, not its earlier -10",
             render > 0 ? getpriority(PRIO_PROCESS, id_t(render)) : 0);
    check(render > 0 && getpriority(PRIO_PROCESS, id_t(render)) == -10, what);
    check(reaped(guest), "the guest was not reaped");
  } else if (strcmp(g_case, "place-cores") == 0 || strcmp(g_case, "place-both") == 0) {
    for (int place = strcmp(g_case, "place-cores") == 0 ? 2 : 3, once = 1; once; once = 0) {
      fake::nice_default(-10);
      Args a;
      a.image = "sound-threads";
      a.frames = 1000;
      a.quiet = 3000;
      a.place = place;
      g_playing = true;
      pthread_t t;
      pthread_create(&t, nullptr, player, nullptr);
      const int lines0 = fake::log_lines("PLACE cores: the render thread on core 3, the guest on cores 0-2");
      int from = 0;
      while (fake::log_line(from) != nullptr) ++from; // this run's lines start here
      static int who[64], nw[256], nv[256];
      static unsigned bits[64];
      const int calls0 = fake::affinity_calls(who, bits, 64);
      const int nice0 = fake::nice_calls(nw, nv, 256);
      start(a);
      check(fake::log_wait("first frame shown", 5000, from) != nullptr, "no first frame");
      const int guest = guest_pid(from);
      char task[64], what[200];
      const int n = fake::affinity_calls(who, bits, 64);
      snprintf(task, sizeof task, "/proc/self/task/%d", n > calls0 ? who[calls0] : 0);
      const int render = n > calls0 && bits[calls0] == 0x8u && access(task, F_OK) == 0 ? who[calls0] : -1;
      snprintf(what, sizeof what, "place %d: the first mask set is not core 3 alone for a thread of the app", place);
      check(render > 0, what);
      snprintf(what, sizeof what, "place %d: the guest was not set to cores 0-2 right after", place);
      check(n > calls0 + 1 && who[calls0 + 1] == guest && bits[calls0 + 1] == 0x7u, what);
      check(fake::log_lines("PLACE cores: the render thread on core 3, the guest on cores 0-2") ==
                lines0 + 1, "no PLACE cores line");
      check(render > 0 && fake::affinity_of(render) == 0x8u, "the render thread not on core 3 in the run");
      const int nn = fake::nice_calls(nw, nv, 256);
      snprintf(what, sizeof what, "place %d: %d nice values set at the start, not %d", place,
               nn - nice0, place == 3 ? 2 : 0);
      check(nn - nice0 == (place == 3 ? 2 : 0), what);
      g_playing = false;
      pthread_join(t, nullptr);
      stop();
      check(fake::log_wait("END ok: frames read ", 5000, from) != nullptr, "the run did not end ok");
      snprintf(what, sizeof what, "place %d: the render thread on mask %#x after the run, not 0xf",
               place, render > 0 ? fake::affinity_of(render) : 0u);
      check(render > 0 && fake::affinity_of(render) == 0xfu, what);
      check(reaped(guest), "the guest was not reaped");
    }
  } else if (strcmp(g_case, "place-order") == 0) {
    fake::nice_default(-10);
    Args a;
    a.image = "sound-threads";
    a.frames = 1000;
    a.quiet = 3000;
    a.place = 3;
    g_playing = true;
    pthread_t t;
    pthread_create(&t, nullptr, player, nullptr);
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    const int guest = guest_pid(0);
    static int nw[64], nv[64], aw[64];
    static unsigned ab[64];
    const int nn = fake::nice_calls(nw, nv, 64), na = fake::affinity_calls(aw, ab, 64);
    int ns = -1, as = -1;
    fake::at_spawn(&ns, &as);
    char what[200];
    snprintf(what, sizeof what, "at the spawn %d nice values and %d masks were set, not 1 and 1 "
             "(the render thread's alone)", ns, as);
    check(ns == 1 && as == 1, what);
    check(nn >= 2 && nv[0] == -16 && nw[1] == guest && nv[1] == -16,
          "not the render thread's -16 before the spawn and the guest's after it");
    check(na >= 2 && ab[0] == 0x8u && aw[0] == nw[0] && aw[1] == guest && ab[1] == 0x7u,
          "not the render thread's core 3 before the spawn and the guest's cores 0-2 after it");
    g_playing = false;
    pthread_join(t, nullptr);
    stop();
    check(fake::log_wait("END ok: frames read ", 5000) != nullptr, "the run did not end ok");
    check(nn >= 1 && getpriority(PRIO_PROCESS, id_t(nw[0])) == -10 &&
              fake::affinity_of(nw[0]) == 0xfu,
          "the render thread not at -10 on cores 0-3 after the run");
    check(reaped(guest), "the guest was not reaped");
  } else if (strcmp(g_case, "place-mask") == 0) {
    fake::nice_default(-10);
    const unsigned masks[3] = {0xffu, 0x17u, 0xfu};
    const int counts[3] = {8, 4, 4};
    for (int i = 0; i < 3; ++i) {
      fake::affinity_default(masks[i]);
      Args a;
      a.image = "sound-threads";
      a.frames = 1000;
      a.quiet = 3000;
      a.place = 3;
      int from = 0;
      while (fake::log_line(from) != nullptr) ++from; // this run's lines start here
      static int aw[64], nw[256], nv[256];
      static unsigned ab[64];
      const int a0 = fake::affinity_calls(aw, ab, 64), n0 = fake::nice_calls(nw, nv, 256);
      start(a);
// The player only once this run's stream is open: before it, stream_last is the last
// run's closed one.
      check(fake::log_wait("audio on", 5000, from) != nullptr, "no stream");
      g_playing = true;
      pthread_t t;
      pthread_create(&t, nullptr, player, nullptr);
      char what[200], line[160];
      snprintf(what, sizeof what, "mask %#x: no first frame", masks[i]);
      check(fake::log_wait("first frame shown", 5000, from) != nullptr, what);
      const int guest = guest_pid(from);
      const int na = fake::affinity_calls(aw, ab, 64), nn = fake::nice_calls(nw, nv, 256);
      snprintf(what, sizeof what, "mask %#x: %d nice values set at the start, not 2", masks[i],
               nn - n0);
      check(nn - n0 == 2 && nv[n0] == -16 && nw[n0 + 1] == guest && nv[n0 + 1] == -16, what);
      const int render = nn > n0 ? nw[n0] : -1;
      snprintf(line, sizeof line,
               "PLACE cores: the render thread may run on %d cores, not cores 0-3: nothing pinned",
               counts[i]);
      if (i < 2) {
        snprintf(what, sizeof what, "mask %#x: %d masks set, not 0", masks[i], na - a0);
        check(na == a0, what);
        snprintf(what, sizeof what, "mask %#x: no line \"%s\"", masks[i], line);
        check(fake::log_wait(line, 0, from) != nullptr, what);
        check(fake::log_wait("PLACE cores: the render thread on core", 0, from) == nullptr,
              "a PLACE cores line says a thread was pinned");
      } else {
        check(na - a0 == 2 && aw[a0] == render && ab[a0] == 0x8u && aw[a0 + 1] == guest &&
                  ab[a0 + 1] == 0x7u,
              "the third run did not pin core 3 and cores 0-2");
      }
      g_playing = false;
      pthread_join(t, nullptr);
      stop();
      snprintf(what, sizeof what, "mask %#x: the run did not end ok", masks[i]);
      check(fake::log_wait("END ok: frames read ", 5000, from) != nullptr, what);
      snprintf(what, sizeof what, "mask %#x: the render thread on %#x at %d after the run",
               masks[i], render > 0 ? fake::affinity_of(render) : 0u,
               render > 0 ? getpriority(PRIO_PROCESS, id_t(render)) : 0);
      check(render > 0 && fake::affinity_of(render) == masks[i] &&
                getpriority(PRIO_PROCESS, id_t(render)) == -10,
            what);
      check(reaped(guest), "the guest was not reaped");
    }
    fake::affinity_default(0xfu);
  } else if (strcmp(g_case, "wake-audio") == 0) {
    enum { kOff, kFill, kDrain, kGuard };
    constexpr uint64_t ms = 1000000ull;
    struct C {
      int phase;
      uint32_t unread;
      uint64_t since;
      uint32_t streak;
      WakeStep want;
      bool underran = false;
    };
    const C cases[] = {
// fill : the mark is the ring's size, the stream starts at 20 frames
        {kFill, 8, 10 * ms, 0, {kFill, false, 32, 0}},
        {kFill, 19, 10 * ms, 0, {kFill, false, 32, 0}},
        {kFill, 20, 10 * ms, 0, {kDrain, true, 32, 0}},
        {kFill, 32, 10 * ms, 0, {kDrain, true, 32, 0}},
// a guest that makes no sound: the 500 ms cap
        {kFill, 0, 499 * ms, 0, {kFill, false, 32, 0}},
        {kFill, 0, 500 * ms, 0, {kDrain, true, 32, 0}},
        {kFill, 0, 3000 * ms, 0, {kOff, true, 8, 0}},
// drain: the mark stays at the ring's size until the ring is below the app's
        {kDrain, 8, 400 * ms, 0, {kDrain, false, 32, 0}},
        {kDrain, 7, 400 * ms, 0, {kGuard, false, 8, 0}},
        {kDrain, 32, 3000 * ms, 0, {kOff, false, 8, 0}},
// guard: recovered after 30 steps in a row with no underrun and the ring at least half its
// mark; an underrun or a lower ring starts the count again
        {kGuard, 4, 700 * ms, 0, {kGuard, false, 8, 1}},
        {kGuard, 8, 700 * ms, 28, {kGuard, false, 8, 29}},
        {kGuard, 4, 700 * ms, 29, {kOff, false, 8, 0}},
        {kGuard, 3, 700 * ms, 29, {kGuard, false, 8, 0}},
        {kGuard, 8, 700 * ms, 29, {kGuard, false, 8, 0}, true},
        {kGuard, 0, 3000 * ms, 0, {kOff, false, 8, 0}},
// off stays off
        {kOff, 0, 10 * ms, 0, {kOff, false, 8, 0}},
    };
    int n = 0;
    for (const C& c : cases) {
      ++n;
      const WakeStep w =
          wake_audio(c.phase, c.unread, 32, 8, c.since, c.streak, c.underran);
      if (w.phase == c.want.phase && w.start == c.want.start &&
          w.high_water == c.want.high_water && w.streak == c.want.streak)
        continue;
      char what[200];
      snprintf(what, sizeof what,
               "wake_audio(phase %d, unread %u, %llu ms, streak %u) = %d %d %u %u, "
               "want %d %d %u %u", c.phase, c.unread,
               (unsigned long long)(c.since / ms), c.streak, w.phase, int(w.start), w.high_water,
               w.streak, c.want.phase, int(c.want.start), c.want.high_water, c.want.streak);
      check(false, what);
    }
    struct P {
      int phase;
      uint32_t unread, newer;
      bool must_show, skip;
    };
    const P presents[] = {
        {kGuard, 3, 1, false, true},  {kDrain, 3, 1, false, true}, {kGuard, 3, 0, false, false},
        {kGuard, 8, 2, false, false}, {kGuard, 3, 2, true, false}, {kFill, 3, 2, false, true},
        {kOff, 0, 2, false, false},
    };
    for (const P& p : presents) {
      ++n;
      if (wake_skip_present(p.phase, p.unread, 8, p.newer, p.must_show) == p.skip) continue;
      char what[160];
      snprintf(what, sizeof what, "wake_skip_present(phase %d, unread %u, newer %u, must %d): want %d",
               p.phase, p.unread, p.newer, int(p.must_show), int(p.skip));
      check(false, what);
    }
    printf("wake-audio: %d cases\n", n);
  } else if (strcmp(g_case, "present-reloads") == 0) {
    // Every frame reloads framebuffer info. Every second load changes the top
    // picture, every third one the bottom. Present both screens if either changes.
    fake::top_change_every(2);
    fake::bottom_change_every(3);
    Args a;
    a.frames = 12;
    a.image = "slow";
    a.skip = 4;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::frames_replayed() == a.frames, "a reload was not replayed");
    check(fake::swaps() == 16, "expected eight presents on each screen");
    for (int f = 1; f <= a.frames; ++f)
      check(fake::frame_shown(f) == (f % 2 == 1 || f % 3 == 1),
            "a changed picture was missed or a repeated pair was shown");
  } else if (strcmp(g_case, "present-interpolate") == 0) {
    fake::screen_change_every(2);
    Args a;
    a.frames = 12;
    a.image = "stepped";
    a.skip = 4;
    a.interpolate = 1;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end && strncmp(end, "END ok", 6) == 0, "interpolated run failed");
    check(fake::frames_replayed() == 12, "interpolation changed the guest frame count");
    check(fake::swaps() == 17, "expected six original pairs plus five top midpoints");
  } else if (strcmp(g_case, "present-changed") == 0 ||
             strcmp(g_case, "present-changed-behind") == 0) {
    const bool behind = strcmp(g_case, "present-changed-behind") == 0;
    if (behind) fake::frame_ms(10);
    else fake::screen_change_every(2);
    Args a;
    a.frames = behind ? 60 : 12;
    a.image = behind ? "frames" : "slow";
    a.skip = 4;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    char want[64];
    snprintf(want, sizeof want, "END ok: frames read %d, published %d,", a.frames, a.frames);
    check(end != nullptr && strncmp(end, want, strlen(want)) == 0,
          "the run did not end ok with every frame read");
    check(fake::log_lines("present: skip rule 4 (changed)") == 1, "the run does not name rule 4");
    check(fake::frames_replayed() == a.frames, "not every frame replayed");
    const int shown = fake::swaps() / 2;
    printf("%s: %d frames, %d swaps, at most %d frames per present\n", g_case, a.frames,
           fake::swaps(), fake::most_frames_per_present());
    char line[200];
    if (behind) {
      snprintf(line, sizeof line, "not shown, a newer frame ready: %d; not shown, unchanged: 0;",
               a.frames - shown);
      check(end != nullptr && strstr(end, line) != nullptr,
            "the END line does not count every frame not shown as behind a newer one");
      check(shown < a.frames, "no frame went unshown behind a full queue");
      check(fake::most_frames_per_present() <= 2, "more than 1 frame in a row went unshown");
      check(fake::most_frames_per_present() == 2, "the cap of 1 frame unshown was not reached");
      check(fake::frame_shown(59) && fake::frame_shown(60), "frame 59 or 60 was not shown");
    } else {
      check(end != nullptr &&
                strstr(end, "not shown, a newer frame ready: 0; not shown, unchanged: 6;") != nullptr,
            "the END line does not count 6 unchanged frames and none behind a newer one");
      bool exact = shown == 6;
      for (int f = 1; f <= 12; ++f) exact = exact && fake::frame_shown(f) == (f % 2 == 1);
      check(exact, "not exactly the frames that changed the screens were shown");
    }
  } else if (strcmp(g_case, "ship-layout") == 0) {
// on the fake's 640x480 surfaces (as the RG DS's) the top screen
// at 1.6x, 640x384 with 48 px above and below, the bottom at 2.0x filling its surface; touch
// takes that placement; the blit is blit.h's sharp shader .
    start(Args());
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::log_lines("present top screen on display 2 surface 640x480 image 400x240 at x=0 "
                          "y=48 size 640x384") == 1,
          "the top screen is not at 640x384, 48 px from the top");
    check(fake::log_lines("present bottom screen on display 0 surface 640x480 image 320x240 at "
                          "x=0 y=0 size 640x480") == 1,
          "the bottom screen does not fill its 640x480 surface");
    check(fake::log_lines("input: bottom screen 320x240 drawn at x=0 y=0 size 640x480 takes the "
                          "touches") == 1,
          "touch is not given the bottom screen's 640x480 placement");
    const char* frag = fake::blit_fragment();
    check(frag != nullptr && strcmp(frag, blit::kFragment) == 0, "the blit's fragment shader is not blit.h's");
    check(!targets::native_screens && fake::log_lines("native:") == 0, "native is on without the extra");
    check(blits_are(240, 400, 0, 240, 320), "the 1x screens are not blitted with reduce 0 at their places");
  } else if (strcmp(g_case, "panel-layout") == 0) {
// --ei lever 8 is the guest's panel
// lever (passed on as --lever 8) and the top screen then fills its 640x480 surface (blit.h
// fill); the bottom screen and touch keep the ship layout. Bit 3 alone decides it.
    check(top_fills_panel(8) && top_fills_panel(12) && top_fills_panel(9) && !top_fills_panel(0) &&
              !top_fills_panel(4) && !top_fills_panel(1),
          "the top's fill does not follow the guest's panel lever (bit 3) alone");
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    Args a;
    a.lever = 8;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::log_lines("present top screen on display 2 surface 640x480 image 400x240 at x=0 "
                          "y=0 size 640x480") == 1,
          "the top screen does not fill its 640x480 surface");
    check(fake::log_lines("present bottom screen on display 0 surface 640x480 image 320x240 at "
                          "x=0 y=0 size 640x480") == 1,
          "the bottom screen does not fill its 640x480 surface");
    check(fake::log_lines("input: bottom screen 320x240 drawn at x=0 y=0 size 640x480 takes the "
                          "touches") == 1,
          "touch is not given the bottom screen's 640x480 placement");
    stop();
    const char* text = slurp(log);
    check(strstr(text, "fake guest: lever 8\n") != nullptr, "--ei lever 8 is not the guest's --lever 8");
  } else if (strcmp(g_case, "defaults") == 0) {
// With native and lever not given (-1) the core runs 2x with lever 0 (msr-linux's default; the
// app passes Settings.java's native, SettingsTest): the guest does not
// implement the panel lever and refuses it by name, so it is not a default. A value given
// replaces its default whole.
    check(resolve_native(-1) == 2 && resolve_lever(-1) == 0, "the defaults are not native 2 and lever 0");
    check(resolve_native(0) == 0 && resolve_native(1) == 1 && resolve_native(2) == 2 &&
              resolve_lever(0) == 0 && resolve_lever(4) == 4 && resolve_lever(1) == 1,
          "a value given is not kept as it is");
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    Args a;
    a.lever = -1;
    a.native = -1;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(targets::native_screens && targets::twice_screens, "no extras: not 2x");
    check(fake::log_lines("present top screen on display 2 surface 640x480 image 800x480 at x=0 "
                          "y=48 size 640x384") == 1,
          "no extras: the 2x top does not take the letterboxed place");
    stop();
    check(strstr(slurp(log), "fake guest: lever") == nullptr, "no extras: passed --lever");
    check(pipeline::levers == 0, "no extras: a renderer lever is set");
    targets::native_screens = targets::twice_screens = false;
// An explicit lever 0 gives the letterboxed top at 2x.
    const int from = fake::log_count();
    Args b;
    b.lever = 0;
    b.native = -1;
    start(b);
    end = fake::log_wait("END ", 5000, from);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the lever 0 run did not end ok");
    check(targets::twice_screens, "--ei lever 0 alone turned 2x off");
    check(fake::log_wait("present top screen on display 2 surface 640x480 image 800x480 at x=0 "
                         "y=48 size 640x384", 0, from) != nullptr,
          "--ei lever 0 did not give the letterboxed 2x top");
    for (int i = 0; i < 100 && running(); ++i) usleep(10000);
    stop();
    targets::native_screens = targets::twice_screens = false;
// The default start (no image extra: the synthetic program) has no default guest lever either;
// an explicit one is kept and the guest refuses an unimplemented lever by name.
    check(resolve_lever(-1, true) == 0 && resolve_lever(8, true) == 8 && resolve_lever(-1, false) == 0,
          "the default lever is not 0");
    const int from2 = fake::log_count();
    Args c;
    c.image = "";
    c.lever = -1;
    c.native = -1;
    start(c);
    end = fake::log_wait("END ", 5000, from2);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the synthetic default run did not end ok");
    stop();
    check(strstr(slurp(log), "fake guest: lever") == nullptr, "the synthetic default run passes --lever");
    targets::native_screens = targets::twice_screens = false;
  } else if (strcmp(g_case, "native-layout") == 0) {
// --ei native 1 sets the renderer's switch (targets.h) and the screens, now at the panels'
// size (the fake's textures 384x640 and 480x640), are drawn 1:1 at the ship layout's places;
// touch keeps the 320x240 mapping over the same placement.
    Args a;
    a.native = 1;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(targets::native_screens, "--ei native 1 did not set targets::native_screens");
    check(fake::log_lines("native: the screens rendered at the panels' size") == 1, "no native line");
    check(fake::log_lines("present top screen on display 2 surface 640x480 image 640x384 at x=0 "
                          "y=48 size 640x384") == 1,
          "the top screen's 640x384 image is not drawn 1:1, 48 px from the top");
    check(fake::log_lines("present bottom screen on display 0 surface 640x480 image 640x480 at "
                          "x=0 y=0 size 640x480") == 1,
          "the bottom screen's 640x480 image does not fill its surface 1:1");
    check(fake::log_lines("input: bottom screen 320x240 drawn at x=0 y=0 size 640x480 takes the "
                          "touches") == 1,
          "touch is not given the bottom screen's 640x480 placement");
    check(blits_are(384, 640, 0, 480, 640), "the panels' images are not blitted with reduce 0 at their places");
    targets::native_screens = false;
  } else if (strcmp(g_case, "native-twice") == 0) {
// --ei native 2 sets both renderer switches (targets.h); the top's
// 800x480 goes to the top's 640x384 place (reduced there, blit.h), the bottom's 640x480 1:1;
// touch keeps its mapping.
    Args a;
    a.native = 2;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(targets::native_screens && targets::twice_screens, "--ei native 2 did not set both switches");
    check(fake::log_lines("native: each screen rendered at twice its size") == 1, "no twice line");
    check(fake::log_lines("present top screen on display 2 surface 640x480 image 800x480 at x=0 "
                          "y=48 size 640x384") == 1,
          "the top screen's 800x480 image is not placed at 640x384, 48 px from the top");
    check(fake::log_lines("present bottom screen on display 0 surface 640x480 image 640x480 at "
                          "x=0 y=0 size 640x480") == 1,
          "the bottom screen's 640x480 image does not fill its surface 1:1");
    check(fake::log_lines("input: bottom screen 320x240 drawn at x=0 y=0 size 640x480 takes the "
                          "touches") == 1,
          "touch is not given the bottom screen's 640x480 placement");
    check(blits_are(480, 800, 1, 480, 640),
          "the 2x top is not blitted reduced onto 640x384, or the bottom's 640x480 not with reduce 0");
    targets::native_screens = targets::twice_screens = false;
  } else if (strcmp(g_case, "native-first-small") == 0) {
// A screen's first image at another size than the later ones (a cropped first transfer, 240
// texels across instead of 480): each size is placed on its own, so that the run ends placed
// for the later size.
    fake::first_top_width(240);
    Args a;
    a.native = 2;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    const char* const first = "present top screen on display 2 surface 640x480 image 800x240 at "
                              "x=0 y=144 size 640x192";
    const char* const later = "present top screen on display 2 surface 640x480 image 800x480 at "
                              "x=0 y=48 size 640x384";
    check(fake::log_lines(first) == 1, "the first image's placement is not logged once");
    check(fake::log_lines(later) == 1, "the later image's size is not placed again");
    int at = -1;
    check(fake::log_wait(first, 0, 0, &at) != nullptr && fake::log_wait(later, 0, at + 1) != nullptr,
          "the later placement does not come after the first");
    check(fake::log_lines("present bottom screen on display 0") == 1,
          "the bottom screen's placement is logged more than once");
    check(fake::blit_draws(480, 800, 640, 384, 1) > 0,
          "no top blit of the 800x480 image reduced onto 640x384");
    fake::first_top_width(0);
    targets::native_screens = targets::twice_screens = false;
  } else if (strcmp(g_case, "native-small") == 0) {
// At 1x on a surface smaller than the image (400x240 on a 320x240 surface, placed 320x192) the
// blit keeps its nearest pick, reduce 0; only --ei native 2 reduces.
    fake::surface_size(320, 240);
    Args a;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::log_lines("present top screen on display 2 surface 320x240 image 400x240 at x=0 "
                          "y=24 size 320x192") == 1,
          "the top screen is not placed 320x192 on a 320x240 surface");
    check(fake::blit_draws(-1, -1, -1, -1, 1) == 0, "a 1x blit onto a smaller place was reduced");
  } else if (strcmp(g_case, "native-off") == 0) {
// Any --ei native but 1 and 2 leaves the switches off: 3 and 0, one run each (-1 is "not given",
// the default of , case "defaults").
    static const int kOff[] = {3, 0};
    for (const int value : kOff) {
      Args a;
      a.native = value;
      const int from = fake::log_count();
      start(a);
      const char* end = fake::log_wait("END ", 5000, from);
      check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
      check(!targets::native_screens && !targets::twice_screens && fake::log_lines("native:") == 0,
            "--ei native other than 1 and 2 turned a switch on");
      check(fake::log_wait("present top screen on display 2 surface 640x480 image 400x240 at x=0 "
                           "y=48 size 640x384", 0, from) != nullptr,
            "the top screen is not the 1x image with --ei native other than 1");
      check(fake::blit_draws(-1, -1, -1, -1, 1) == 0, "a blit was reduced with --ei native other than 1 and 2");
      for (int i = 0; i < 100 && running(); ++i) usleep(10000);
      stop();
    }
  } else if (strcmp(g_case, "gyro") == 0 || strcmp(g_case, "gyro-none") == 0) {
    // the sensor thread (app/jni/motion.cpp) on the sensor stand-ins. gyro: the
    // gyroscope and the accelerometer on at the run's start, at their minimum delays (setEventRate
    // after enableSensor); 51 gyro events 10 ms apart at 1 rad/s about the sensor's Z are 0.5 rad
    // of yaw in the boundary's sample (read as the guest reads it), with the pad pressed before,
    // and no pitch or roll; pause() turns both off (an event is refused), resume() on again, and
    // its first event only re-anchors though it is 10 ms after the last (11 events: 0.1 rad more);
    // stop() ends the thread, its queue destroyed with both off. gyro-none: no gyroscope: the run
    // says aiming by motion is off and goes on, no queue is left.
    const bool none = strcmp(g_case, "gyro-none") == 0;
    if (none) fake::sensors_present(false, true);
    Args a;
    a.image = "slow";
    a.frames = 1000;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    if (none) {
      check(fake::log_wait("motion: no gyroscope (no sensor): aiming by motion is off", 2000) != nullptr,
            "no line says the gyroscope is missing");
      check(running(), "the run did not go on without a gyroscope");
    } else {
      check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 2000) &&
                fake::sensor_wait_enabled(ASENSOR_TYPE_ACCELEROMETER, true, 2000),
            "the sensors were not turned on at the start");
      // The looper takes the wake fd and the queue without callbacks only when prepared with
      // ALOOPER_PREPARE_ALLOW_NON_CALLBACKS (fake_sensor.cpp, the Looper page): no call failed.
      check(fake::log_lines("motion: FAIL") == 0, "a sensor-thread call failed at the start");
      check(fake::sensor_rate_us(ASENSOR_TYPE_GYROSCOPE) == 5000 &&
                fake::sensor_rate_us(ASENSOR_TYPE_ACCELEROMETER) == 10000,
            "the sensors' rates are not their minimum delays");
      char bpath[1300];
      snprintf(bpath, sizeof bpath, "%s/boundary.bin", g_files);
      const int fd = open(bpath, O_RDONLY);
      void* base = fd < 0 ? MAP_FAILED : mmap(nullptr, boundary::kFileBytes, PROT_READ, MAP_SHARED, fd, 0);
      check(base != MAP_FAILED, "the boundary file could not be mapped");
      if (base != MAP_FAILED) {
        const boundary::Control& ctl = *static_cast<const boundary::Control*>(base);
        constexpr double kUnitsPerRad = 180.0 / 3.14159265358979323846 * 65536.0;
        // Whether the sample's yaw is within a unit of `rad` once the thread has taken every event
        // pushed (up to 2 s; the value then still the same 200 ms later: a yaw that only passes
        // `rad` on its way does not count).
        auto wait_yaw = [&](double rad, boundary::Input* in) {
          auto at = [&] {
            return boundary::read_input(ctl, in) &&
                   fabs(double(int32_t(in->gyro_yaw)) - rad * kUnitsPerRad) <= 1.0;
          };
          for (int i = 0; i < 2000; ++i) {
            if (at()) {
              usleep(200000);
              return at();
            }
            usleep(1000);
          }
          return false;
        };
        pad(0x001);
        int64_t t = 1'000'000'000;
        for (int i = 0; i <= 50; ++i, t += 10'000'000) {
          fake::sensor_push(ASENSOR_TYPE_ACCELEROMETER, t - 1, 0.0f, 0.0f, 9.81f);
          check(fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, t, 0.0f, 0.0f, 1.0f), "a gyro event was refused");
        }
        t -= 10'000'000;  // the last event's time
        boundary::Input in;
        check(wait_yaw(0.5, &in), "the yaw of 0.5 rad did not reach the boundary");
        printf("yaw %d units (0.5 rad = %.1f), pitch %d, roll %d, pad 0x%03x\n", int32_t(in.gyro_yaw),
               0.5 * kUnitsPerRad, int32_t(in.gyro_pitch), int32_t(in.gyro_roll), unsigned(in.pad));
        check(in.gyro_pitch == 0 && in.gyro_roll == 0, "a turn about Z moved pitch or roll");
        check(in.pad == 0x001, "the sample with the angles lost the pad");
        // The accelerometer's (0, 0, 9.81) of every event before is the sample's gravity, 1 g on
        // z (boundary.h, "Motion").
        printf("gravity %d %d %d\n", in.grav_x, in.grav_y, in.grav_z);
        check(in.grav_x == 0 && in.grav_y == 0 && in.grav_z == 512, "the sample's gravity is not (0, 0, 512)");
        // The once-a-second line (motion_core describe) after the turn: its angles and gravity.
        const int line_from = fake::log_count();
        const char* line = fake::log_wait("motion: gyro ", 2500, line_from);
        check(line != nullptr && strstr(line, "gravity +0.00 +0.00 +9.81 m/s^2, angles yaw +28.648 "
                                              "pitch +0.000 roll +0.000 deg") != nullptr,
              "no once-a-second motion line with the angles and gravity after the turn");
        pause_run();
        check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, false, 2000) &&
                  fake::sensor_wait_enabled(ASENSOR_TYPE_ACCELEROMETER, false, 2000),
              "pause() did not turn the sensors off");
        check(!fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, t + 5'000'000, 0.0f, 0.0f, 1.0f),
              "a gyro event was taken while paused");
        resume();
        check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 2000) &&
                  fake::sensor_rate_us(ASENSOR_TYPE_GYROSCOPE) == 5000,
              "resume() did not turn the gyroscope on again at its minimum delay");
        for (int i = 1; i <= 11; ++i)
          check(fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, t + i * 10'000'000, 0.0f, 0.0f, 1.0f),
                "a gyro event was refused");
        check(wait_yaw(0.6, &in), "after the resume the yaw is not 0.6 rad (its first event integrated?)");
        printf("after the resume yaw %d units (0.6 rad = %.1f)\n", int32_t(in.gyro_yaw), 0.6 * kUnitsPerRad);
        munmap(base, boundary::kFileBytes);
      }
      if (fd >= 0) close(fd);
    }
    stop();
    check(fake::log_wait("END ", 2000) != nullptr, "the run did not end");
    check(fake::sensor_queues_live() == 0, "a sensor queue is left after stop()");
    check(!fake::sensor_enabled(ASENSOR_TYPE_GYROSCOPE) &&
              !fake::sensor_enabled(ASENSOR_TYPE_ACCELEROMETER),
          "a sensor is left on after stop()");
    check(fake::sensor_misuse() == 0, "the sensor API was misused");
    if (!none)
      check(fake::log_lines("motion: the sensor thread ends") == 1, "the sensor thread did not end once");
  } else if (strcmp(g_case, "gyro-options") == 0) {
    // --ei gyro 0 starts no sensor; --ei
    // gyrosens 0 (out of 1-1000) is named and starts none either; --ei gyrosens 50 --ei
    // gyroinvert 5 (bit 2 ignored) gives 1 rad/s about X and Y for 0.5 s as yaw -0.25 rad (half,
    // inverted) and pitch +0.25 rad (half).
    Args a;
    a.image = "slow";
    a.frames = 1000;
    a.gyro = 0;
    start(a);
    check(fake::log_wait("motion: --ei gyro 0: aiming by motion is off", 5000) != nullptr,
          "--ei gyro 0 is not named");
    check(fake::log_wait("motion: off: the angles stay 0", 5000) != nullptr, "--ei gyro 0 started a thread");
    stop();
    a.gyro = 1, a.gyrosens = 0;
    start(a);
    check(fake::log_wait("motion: FAIL --ei gyrosens 0 is not 1-1000: aiming by motion is off", 5000) != nullptr,
          "--ei gyrosens 0 is not refused by name");
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame with gyrosens 0");
    stop();
    check(fake::sensor_enables() == 0, "a sensor was turned on with gyro 0 or gyrosens 0");
    a.gyrosens = 50, a.gyroinvert = 5;
    const int from = fake::log_count();
    start(a);
    // (the boundary file is made anew at the run's start: mapped only once its first frame shows)
    check(fake::log_wait("first frame shown", 5000, from) != nullptr, "no first frame of the third run");
    check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 5000), "the gyroscope did not start");
    for (int i = 0; i <= 50; ++i)
      fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, 1'000'000'000 + int64_t(i) * 10'000'000, 1.0f, 0.0f, 1.0f);
    char bpath[1300];
    snprintf(bpath, sizeof bpath, "%s/boundary.bin", g_files);
    const int fd = open(bpath, O_RDONLY);
    void* base = fd < 0 ? MAP_FAILED : mmap(nullptr, boundary::kFileBytes, PROT_READ, MAP_SHARED, fd, 0);
    check(base != MAP_FAILED, "the boundary file could not be mapped");
    if (base != MAP_FAILED) {
      const boundary::Control& ctl = *static_cast<const boundary::Control*>(base);
      const double want = 0.25 * 180.0 / 3.14159265358979323846 * 65536.0;
      boundary::Input in;
      bool ok = false;
      for (int i = 0; i < 2000 && !ok; ++i) {
        ok = boundary::read_input(ctl, &in) && fabs(double(int32_t(in.gyro_yaw)) + want) <= 1.0 &&
             fabs(double(int32_t(in.gyro_pitch)) - want) <= 1.0;
        if (!ok) usleep(1000);
      }
      printf("yaw %d pitch %d roll %d (0.25 rad = %.1f)\n", int32_t(in.gyro_yaw),
             int32_t(in.gyro_pitch), int32_t(in.gyro_roll), want);
      check(ok && in.gyro_roll == 0, "gyrosens 50 gyroinvert 5 did not give yaw -0.25 and pitch +0.25 rad");
      munmap(base, boundary::kFileBytes);
    }
    if (fd >= 0) close(fd);
    stop();
    check(fake::sensor_queues_live() == 0 && fake::sensor_misuse() == 0, "a sensor queue is left or misused");
    // a fourth run with --ei gyro 0 after the turned one: a pad press writes a sample,
    // and its angles are 0 (boundary.h, "Motion"), not the third run's.
    a.gyro = 0;
    const int from4 = fake::log_count();
    start(a);
    check(fake::log_wait("first frame shown", 5000, from4) != nullptr, "no first frame of the fourth run");
    pad(0x002);
    const int fd4 = open(bpath, O_RDONLY);
    void* base4 = fd4 < 0 ? MAP_FAILED : mmap(nullptr, boundary::kFileBytes, PROT_READ, MAP_SHARED, fd4, 0);
    check(base4 != MAP_FAILED, "the fourth run's boundary file could not be mapped");
    if (base4 != MAP_FAILED) {
      const boundary::Control& ctl = *static_cast<const boundary::Control*>(base4);
      boundary::Input in;
      bool ok = false;
      for (int i = 0; i < 2000 && !ok; ++i) {
        ok = boundary::read_input(ctl, &in) && in.pad == 0x002;
        if (!ok) usleep(1000);
      }
      printf("fourth run: pad 0x%03x yaw %d pitch %d roll %d\n", unsigned(in.pad), int32_t(in.gyro_yaw),
             int32_t(in.gyro_pitch), int32_t(in.gyro_roll));
      check(ok && in.gyro_yaw == 0 && in.gyro_pitch == 0 && in.gyro_roll == 0,
            "a run with --ei gyro 0 wrote the last run's angles");
      munmap(base4, boundary::kFileBytes);
    }
    if (fd4 >= 0) close(fd4);
    stop();
  } else if (strcmp(g_case, "gyro-bounds") == 0) {
    // --ei gyrosens's range 1-1000 at both ends (app.cpp motion_options).
    // 1001 and -1 are refused by name and turn on no sensor; 1000 is taken: 1 rad/s about Z for
    // 0.1 s is 1 rad of yaw (ten times the turn) in the boundary's sample.
    Args a;
    a.image = "slow";
    a.frames = 1000;
    a.gyrosens = 1001;
    start(a);
    check(fake::log_wait("motion: FAIL --ei gyrosens 1001 is not 1-1000: aiming by motion is off", 5000) != nullptr,
          "--ei gyrosens 1001 is not refused by name");
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame with gyrosens 1001");
    stop();
    a.gyrosens = -1;
    int from = fake::log_count();
    start(a);
    check(fake::log_wait("motion: FAIL --ei gyrosens -1 is not 1-1000: aiming by motion is off", 5000, from) != nullptr,
          "--ei gyrosens -1 is not refused by name");
    stop();
    check(fake::sensor_enables() == 0, "a sensor was turned on with gyrosens 1001 or -1");
    a.gyrosens = 1000;
    from = fake::log_count();
    start(a);
    check(fake::log_wait("first frame shown", 5000, from) != nullptr, "no first frame with gyrosens 1000");
    check(fake::log_wait("motion: FAIL --ei gyrosens", 0, from) == nullptr, "--ei gyrosens 1000 was refused");
    check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 5000), "the gyroscope did not start at gyrosens 1000");
    for (int i = 0; i <= 10; ++i)
      fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, 1'000'000'000 + int64_t(i) * 10'000'000, 0.0f, 0.0f, 1.0f);
    char bpath[1300];
    snprintf(bpath, sizeof bpath, "%s/boundary.bin", g_files);
    const int fd = open(bpath, O_RDONLY);
    void* base = fd < 0 ? MAP_FAILED : mmap(nullptr, boundary::kFileBytes, PROT_READ, MAP_SHARED, fd, 0);
    check(base != MAP_FAILED, "the boundary file could not be mapped");
    if (base != MAP_FAILED) {
      const boundary::Control& ctl = *static_cast<const boundary::Control*>(base);
      const double want = 180.0 / 3.14159265358979323846 * 65536.0;  // 1 rad
      boundary::Input in;
      bool ok = false;
      for (int i = 0; i < 2000 && !ok; ++i) {
        ok = boundary::read_input(ctl, &in) && fabs(double(int32_t(in.gyro_yaw)) - want) <= 2.0;
        if (!ok) usleep(1000);
      }
      printf("gyrosens 1000: yaw %d (1 rad = %.1f)\n", int32_t(in.gyro_yaw), want);
      check(ok, "gyrosens 1000 did not give ten times the turn");
      munmap(base, boundary::kFileBytes);
    }
    if (fd >= 0) close(fd);
    stop();
    check(fake::sensor_queues_live() == 0 && fake::sensor_misuse() == 0, "a sensor queue is left or misused");
  } else if (strcmp(g_case, "gyro-stop-busy") == 0) {
    // stop() while the sensor thread is busy in a slow
    // ASensorEventQueue_getEvents (400 ms, fake::sensor_stall). When stop() returns the thread has
    // ended (its line logged once), its sensors are off and its queue destroyed - the join, not a
    // thread still in its queue - and a second run's thread then starts on a fresh queue (the
    // fake's one queue at a time unmisused).
    Args a;
    a.image = "slow";
    a.frames = 1000;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 2000), "the gyroscope did not start");
    fake::sensor_stall(400);
    fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, 1'000'000'000, 0.0f, 0.0f, 0.001f);
    usleep(50000);  // the thread is in the stalled call (or enters it after the stop: the same)
    stop();
    check(fake::log_lines("motion: the sensor thread ends") == 1, "stop() returned before the sensor thread ended");
    check(fake::sensor_queues_live() == 0, "stop() returned with the sensor queue still there");
    check(!fake::sensor_enabled(ASENSOR_TYPE_GYROSCOPE) && !fake::sensor_enabled(ASENSOR_TYPE_ACCELEROMETER),
          "stop() returned with a sensor still on");
    const int from = fake::log_count();
    start(a);
    check(fake::log_wait("first frame shown", 5000, from) != nullptr, "no first frame of the second run");
    check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 2000), "the second run's gyroscope did not start");
    stop();
    check(fake::log_lines("motion: the sensor thread ends") == 2, "the second run's sensor thread did not end at stop()");
    check(fake::sensor_queues_live() == 0 && fake::sensor_misuse() == 0, "a sensor queue is left or misused");
  } else if (strcmp(g_case, "gyro-race") == 0) {
    // the sample's two writers at once.
    // In 16 rounds a pusher feeds 1000 gyro events each (1 ms apart, +1 rad/s about Z) as fast as
    // the sensor thread takes them, while this (the UI) thread moves the stick back and forth
    // with no pause and presses and releases A, each press shorter than a frame; a third thread
    // is the guest, take_input's steps every 0.3 ms, acknowledging as the guest does. With
    // input.cpp's g_mu around each change and write of the sample: the yaw read never goes back
    // (a writer's older copy of the angles written after the newer), every press reaches one of
    // the next three frames that read a sample (the latch never cleared or lost between the
    // writers), and after each round, both writers quiet, a read succeeds and holds the whole
    // turn so far - the sequence word is never left odd, no sensor sample lost.
    Args a;
    a.image = "slow";
    a.frames = 1000;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 2000), "the gyroscope did not start");
    char bpath[1300];
    snprintf(bpath, sizeof bpath, "%s/boundary.bin", g_files);
    const int fd = open(bpath, O_RDWR);
    void* base = fd < 0 ? MAP_FAILED
                        : mmap(nullptr, boundary::kFileBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    check(base != MAP_FAILED, "the boundary file could not be mapped");
    if (base != MAP_FAILED) {
      boundary::Control& ctl = *static_cast<boundary::Control*>(base);
      constexpr double kUnitsPerRad = 180.0 / 3.14159265358979323846 * 65536.0;
      constexpr int kRounds = 16, kPerRound = 1000, kPresses = 160;
      struct Push {
        std::atomic<bool> on{false};
        int from = 0;
      } push_state;
      std::atomic<bool> reading{true};
      std::atomic<int> frames{0}, want{-1}, seen{-1}, backwards{0}, failed_reads{0};
      std::atomic<int32_t> worst{0};
      auto push = [](void* p) -> void* {
        Push& ps = *static_cast<Push*>(p);
        for (int i = ps.from, tries = 0; i < ps.from + kPerRound && tries < 20000; ++i) {
          while (!fake::sensor_push(ASENSOR_TYPE_GYROSCOPE, 1'000'000'000 + int64_t(i) * 1'000'000, 0.0f,
                                    0.0f, 1.0f) && ++tries < 20000)
            usleep(100);
          if (i % 8 == 7) usleep(1000);
        }
        ps.on.store(false);
        return nullptr;
      };
      struct Guest {
        boundary::Control* c;
        std::atomic<bool>* reading;
        std::atomic<int>*frames, *want, *seen, *backwards, *failed;
        std::atomic<int32_t>* worst;
      } g = {&ctl, &reading, &frames, &want, &seen, &backwards, &failed_reads, &worst};
      auto take = [](void* p) -> void* {
        Guest& g = *static_cast<Guest*>(p);
        boundary::Reader r;
        uint32_t before = 0;
        bool first = true;
        while (g.reading->load()) {
          // boundary::take_input, step by step, to count only the frames whose read succeeded
          // (a read that met a writer the host preempted takes nothing).
          uint32_t seq = 0;
          boundary::Input in;
          const bool ok = boundary::read_input(*g.c, &in, 64, &seq);
          if (ok) {
            if (seq != r.seq) r.taken = false;
            r.last = in;
            r.seq = seq;
            __atomic_store_n(&g.c->input_ack, seq, __ATOMIC_RELEASE);
          } else {
            g.failed->fetch_add(1);
          }
          const uint32_t buttons = r.taken ? r.last.pad : r.last.pad | r.last.pressed;
          r.taken = true;
          if (!first) {
            const int32_t d = boundary::gyro_delta(r.last.gyro_yaw, before);
            if (d < 0) {
              g.backwards->fetch_add(1);
              if (d < g.worst->load()) g.worst->store(d);
            }
          }
          first = false;
          before = r.last.gyro_yaw;
          if (buttons & 0x001) g.seen->store(g.want->load());
          if (ok) g.frames->fetch_add(1);
          usleep(300);
        }
        return nullptr;
      };
      pthread_t guest;
      pthread_create(&guest, nullptr, take, &g);
      int press = 0, lost = 0, unsettled = 0;
      for (int round = 0; round < kRounds; ++round) {
        push_state.from = round * kPerRound;
        push_state.on.store(true);
        pthread_t pusher;
        pthread_create(&pusher, nullptr, push, &push_state);
        for (int k = 0; push_state.on.load(); ++k) {
          stick((k & 1) ? 0.5f : 0.6f, 0.0f);
          if (k % 64 == 0 && press < kPresses) {
            want.store(press);
            pad(0x001);
            pad(0x000);
            const int f0 = frames.load();
            while (frames.load() < f0 + 3)
              stick((++k & 1) ? 0.5f : 0.6f, 0.0f);
            if (seen.load() != press) ++lost;
            ++press;
          }
        }
        pthread_join(pusher, nullptr);
        // Both writers quiet once the sensor thread has taken the round's last event.
        const double want_units = double((round + 1) * kPerRound - 1) * 1e-3 * kUnitsPerRad;
        boundary::Input in;
        bool settled = false;
        for (int i = 0; i < 1000 && !settled; ++i) {
          settled = boundary::read_input(ctl, &in) && fabs(double(int32_t(in.gyro_yaw)) - want_units) <= 2.0;
          if (!settled) usleep(1000);
        }
        if (!settled) {
          printf("round %d: no read holds the turn so far (%.1f units)\n", round, want_units);
          ++unsettled;
        }
      }
      reading.store(false);
      pthread_join(guest, nullptr);
      printf("presses %d lost %d, frames %d, yaw backwards %d (worst %d units), failed reads %d, rounds unsettled %d\n",
             press, lost, frames.load(), backwards.load(), int(worst.load()), failed_reads.load(), unsettled);
      check(press >= 100, "fewer than 100 presses raced the sensor thread");
      check(lost == 0, "a press shorter than a frame did not reach the next frames (the latch lost)");
      check(backwards.load() == 0, "the yaw went back while the two threads wrote the sample");
      check(unsettled == 0,
            "with both writers quiet no read held the turn so far (the sequence word left odd, or a sample lost)");
      munmap(base, boundary::kFileBytes);
    }
    if (fd >= 0) close(fd);
    stop();
    check(fake::sensor_queues_live() == 0 && fake::sensor_misuse() == 0, "a sensor queue is left or misused");
  } else if (strcmp(g_case, "touch-lift") == 0 || strcmp(g_case, "touch-placed") == 0 ||
             strcmp(g_case, "touch-placed-panel") == 0) {
// touch-lift: on the RG DS's 640x480 panel, lifting the finger (Input.java
// hands touch(false, 0, 0)) is no touch, though (0, 0) is a pixel of the image. touch-placed:
// on a 700x600 surface the bottom screen is drawn 700x525 with 37 rows below it and 38 above
// (blit::place; GL counts y from the bottom), so a tap maps by present's placement - its
// size, not the surface's, and its top-left corner y = 600 - 37 - 525 = 38, not 37:
// floor(x * 320 / 700), floor((y - 38) * 240 / 525).
// touch-placed-panel (check panel): the same with --ei lever 8; the top fills its
// 700x600 surface (blit::fill), the bottom and its taps are placed exactly as without it.
    const bool panel = strcmp(g_case, "touch-placed-panel") == 0;
    const bool placed = panel || strcmp(g_case, "touch-placed") == 0;
    if (placed) fake::surface_size(700, 600);
    fake::frame_ms(50);
    Args a;
    a.frames = 40;
    if (panel) a.lever = 8;
    start(a);
    check(fake::log_wait(placed ? "input: bottom screen 320x240 drawn at x=0 y=38 size 700x525"
                                : "input: bottom screen 320x240 drawn at x=0 y=0 size 640x480",
                         5000) != nullptr,
          "the bottom screen was not placed");
    if (panel)
      check(fake::log_wait("present top screen on display 2 surface 700x600 image 400x240 at x=0 y=0 size 700x600",
                           5000) != nullptr,
            "with the panel lever the top does not fill its 700x600 surface");
    struct Tap {
      bool down;
      float x, y;
      const char* line;
    };
    const Tap lift[] = {
        {true, 2.0f, 6.0f, "input: touch down at 2.0 6.0 -> 1 3"},
        {false, 0.0f, 0.0f, "input: touch up at 0.0 0.0 -> 0 0"},
        {true, 0.0f, 0.0f, "input: touch down at 0.0 0.0 -> 0 0"},
        {false, 0.0f, 0.0f, "input: touch up at 0.0 0.0 -> 0 0"},
    };
    const Tap moved[] = {
        {true, 350.0f, 300.0f, "input: touch down at 350.0 300.0 -> 160 119"},
        {true, 10.0f, 37.5f, "input: touch up at 10.0 37.5 -> 0 0"},
        {true, 699.9f, 562.9f, "input: touch down at 699.9 562.9 -> 319 239"},
        {true, 10.0f, 563.0f, "input: touch up at 10.0 563.0 -> 0 0"},
        {true, 10.0f, 38.0f, "input: touch down at 10.0 38.0 -> 4 0"},
        {false, 0.0f, 0.0f, "input: touch up at 0.0 0.0 -> 0 0"},
    };
    const Tap* taps = placed ? moved : lift;
    const size_t n = placed ? sizeof moved / sizeof moved[0] : sizeof lift / sizeof lift[0];
    for (size_t i = 0; i < n; ++i) {
      const Tap& t = taps[i];
      const int from = fake::log_count();
      touch_input(t.down, t.x, t.y);
      const char* l = fake::log_wait("input: touch", 0, from);
      check(l != nullptr && strcmp(l, t.line) == 0, t.line);
      if (l != nullptr && strcmp(l, t.line) != 0) printf("  got: %s\n", l);
    }
    const char* end = fake::log_wait("END ", 10000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    fake::frame_ms(0);
  } else if (strcmp(g_case, "touch-scaled") == 0) {
// a tap on the lower panel during a run, as showed it on the device (the
// app's "input: touch" line): the bottom screen fills the 640x480 surface at 2.0x, so surface
// point (x, y) is bottom-screen pixel (x / 2, y / 2), the corners included, and a point at
// the surface's right edge (640) is no touch.
    fake::frame_ms(50);
    Args a;
    a.frames = 40;
    start(a);
    check(fake::log_wait("input: bottom screen 320x240 drawn at x=0 y=0 size 640x480", 5000) != nullptr,
          "the bottom screen was not placed");
    struct Tap {
      float x, y;
      const char* line;
    };
    const Tap taps[] = {
        {300.0f, 200.0f, "input: touch down at 300.0 200.0 -> 150 100"},
        {640.0f, 200.0f, "input: touch up at 640.0 200.0 -> 0 0"},
        {639.5f, 479.5f, "input: touch down at 639.5 479.5 -> 319 239"},
        {-0.5f, 10.0f, "input: touch up at -0.5 10.0 -> 0 0"},
        {0.0f, 0.0f, "input: touch down at 0.0 0.0 -> 0 0"},
        {10.0f, 480.0f, "input: touch up at 10.0 480.0 -> 0 0"},
        {1.0f, 3.0f, "input: touch down at 1.0 3.0 -> 0 1"},
    };
    for (const Tap& t : taps) {
      const int from = fake::log_count();
      touch_input(true, t.x, t.y);
      const char* l = fake::log_wait("input: touch", 0, from);
      check(l != nullptr && strcmp(l, t.line) == 0, t.line);
      if (l != nullptr && strcmp(l, t.line) != 0) printf("  got: %s\n", l);
    }
    touch_input(false, 0, 0);
    const char* end = fake::log_wait("END ", 10000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    fake::frame_ms(0);
  } else if (strcmp(g_case, "end-text") == 0) {
    fake::frame_ms(100);
    fake::stop_at_frame(3);
    Args a;
    a.frames = 20;
    start(a);
    const char* during = ended();
    check(during == nullptr, "ended() gave a line while the run went on");
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 &&
              strstr(end, "ended: a frame did not replay") != nullptr,
          "the run did not end FAIL on the frame that did not replay");
    for (int i = 0; i < 200 && running(); ++i) {
      struct timespec t = {0, 10000000};
      nanosleep(&t, nullptr);
    }
    const char* why = ended();
    check(why != nullptr && strstr(why, "The game stopped") == why &&
              strstr(why, "pica: fake session") != nullptr,
          "ended() does not name the stop and the replay's line");
    if (why != nullptr) printf("ended: %s\n", why);
    check_end_log("fake guest: frames, 20 frames\n", "ended: a frame did not replay", "end-text");
    const uint64_t first = g_run;
    stop();
    fake::stop_at_frame(-1);
    fake::frame_ms(0);
    const int from = fake::log_count();
    a.frames = 5;
    start(a);
    const char* end2 = fake::log_wait("END ", 5000, from);
    check(end2 != nullptr && strncmp(end2, "END ok", 6) == 0, "the second run did not end ok");
    for (int i = 0; i < 200 && running(); ++i) {
      struct timespec t = {0, 10000000};
      nanosleep(&t, nullptr);
    }
    const char* why2 = ended();
    check(why2 != nullptr && strncmp(why2, "The run ended: ", 15) == 0,
          "ended() of a run that reached its frames does not say it ended");
    if (why2 != nullptr) printf("ended: %s\n", why2);
    check(ended(first) == nullptr, "an older run's number gets a line");
    char newest[1400];
    check(end_logs(newest, sizeof newest) == 1, "a run that ended ok left an end log");
    stop();
  } else if (strcmp(g_case, "guest-stop") == 0) {
// The guest's STOP (exit 3, fake guest "stop") ends the run FAIL by name, its STOP line goes
// to logcat, the player is told what stopped and that the save is kept, and no run starts
// after it.
    Args a;
    a.image = "stop";
    a.frames = 3;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 &&
              strstr(end, "guest exit 3;") != nullptr &&
              strstr(end, "ended: the guest stopped") != nullptr,
          "the guest's STOP did not end the run FAIL with 'ended: the guest stopped'");
    check(fake::log_lines("guest: STOP forced at frame 3 (test)") == 1,
          "the guest's STOP line is not in logcat once");
// the guest's title line is copied to logcat once (title_step).
    check(fake::log_lines("guest: title Samus Returns EUR") == 1,
          "the guest's title line is not in logcat once");
    for (int i = 0; i < 200 && running(); ++i) usleep(10000);
    const char* why = ended();
    const char* want = "The game reached something this port does not do yet: forced at frame 3 "
                       "(test). Your save is kept; the next start continues from it.";
    check(why != nullptr && strncmp(why, want, strlen(want)) == 0 &&
              strstr(why, "(SELECT+L3+R3 loads the last state)") != nullptr,
          "ended() does not name the STOP, the kept save and the load hint");
    if (why != nullptr) printf("ended: %s\n", why);
    usleep(300000);
    check(fake::log_lines("guest started:") == 1 && !running(), "a run started after the STOP");
// The end log (end_log.h): the guest's log's end and the END line, named to the player.
    check_end_log("guest: STOP forced at frame 3 (test)\n", "ended: the guest stopped", "guest-stop");
    char newest[1400], named[1500];
    end_logs(newest, sizeof newest);
    snprintf(named, sizeof named, " The log: %s. (SELECT+L3+R3", newest);
    check(why != nullptr && strstr(why, named) != nullptr, "ended() does not name the end log");
// <files>/logs of a run with private saves is the app's private 0700 folder
// (private_dir.h).
    char logs_dir[1300];
    snprintf(logs_dir, sizeof logs_dir, "%s/logs", g_files);
    struct stat lst;
    check(lstat(logs_dir, &lst) == 0 && S_ISDIR(lst.st_mode) && (lst.st_mode & 07777) == 0700,
          "<files>/logs is not a 0700 directory");
    stop();
  } else if (strcmp(g_case, "end-log-text") == 0) {
// the end log's name in the player's line (app.cpp append_log_path, into a
// 768-byte g_end_text): the whole path when it fits, else the file name in the logs folder,
// else nothing; never a cut path, always terminated.
    char text[768], path[1300];
    snprintf(text, sizeof text, "The run ended (FAIL): x.");
    append_log_path(text, sizeof text, "/storage/emulated/0/Samus-Returns/logs/20261209-120000.txt");
    check(strcmp(text, "The run ended (FAIL): x. The log: /storage/emulated/0/Samus-Returns/logs/20261209-120000.txt.") == 0,
          "a path that fits is not named whole");
    memset(path, 'd', sizeof path);
    memcpy(path, "/storage/", 9);
    snprintf(path + 1000, sizeof path - 1000, "/Samus-Returns/logs/20261209-120000-1.txt");
    snprintf(text, sizeof text, "The run ended (FAIL): x.");
    append_log_path(text, sizeof text, path);
    check(strcmp(text, "The run ended (FAIL): x. The log: 20261209-120000-1.txt in the logs folder.") == 0,
          "a path too long for the line is not given as the file name in the logs folder");
    memset(text, 'a', sizeof text);
    text[740] = '\0';
    append_log_path(text, sizeof text, path);
    check(strlen(text) == 740, "a line with no room for the name was changed");
    text[700] = '\0';
    append_log_path(text, sizeof text, "/storage/emulated/0/Samus-Returns/logs/20261209-120000.txt");
    check(strlen(text) < sizeof text && strcmp(text + 700, " The log: 20261209-120000.txt in the logs folder.") == 0,
          "a line with room for the name only does not get the name");
  } else if (strcmp(g_case, "stop-frame") == 0) {
// --ei stop_frame 7 reaches the guest as --stop-at-frame 7, named in logcat;
// 0 and -1 pass nothing.
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    const int given[3] = {7, 0, -1};
    for (int i = 0; i < 3; ++i) {
      const int from = fake::log_count();
      Args a;
      a.stop_frame = given[i];
      start(a);
      check(fake::log_wait("END ok", 5000, from) != nullptr, "the run did not end ok");
      stop();
      const char* text = slurp(log);
      const bool named = fake::log_wait("guest: --stop-at-frame 7 (the intent's stop_frame)", 0, from) != nullptr;
      if (i == 0)
        check(strstr(text, "fake guest: stop-at-frame 7\n") != nullptr && named,
              "--ei stop_frame 7 is not the guest's --stop-at-frame 7");
      else
        check(strstr(text, "fake guest: stop-at-frame") == nullptr && !named,
              "--ei stop_frame 0 or -1 passed --stop-at-frame on");
    }
  } else if (strcmp(g_case, "language") == 0) {
// Main.java's language (Locale.getLanguage or --es language) reaches the
// guest as --language when it is 2 to 8 letters a-z; anything else is named and left out.
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    const char* given[4] = {"de", "", "DE", "abcdefghi"};
    for (int i = 0; i < 4; ++i) {
      const int from = fake::log_count();
      Args a;
      a.language = given[i];
      start(a);
      check(fake::log_wait("END ok", 5000, from) != nullptr, "the run did not end ok");
      stop();
      const char* text = slurp(log);
      const bool named = fake::log_wait("guest: language '", 0, from) != nullptr; // a prefix
      if (i == 0)
        check(strstr(text, "fake guest: language de\n") != nullptr && !named, "--es language de is not the guest's --language de");
      else
        check(strstr(text, "fake guest: language") == nullptr && named == (i >= 2),
              "an empty or malformed language was passed on, or a malformed one not named");
    }
  } else if (strcmp(g_case, "imported") == 0) {
    // An imported game's run: the guest's --romfs is exactly Main.java's
    // "<files>/game/romfs.bin:0:<size>", its image <files>/game/code.elf. A spec of another path,
    // another offset, a size of 0, a .part name, or one beside an image or romfs ends the start by
    // name and starts no guest. Its shared save folder passes the shape check (on the host
    // /storage cannot be made, so the start ends there, by that name).
    char log[1300], spec[1300], game[1300], abs_files[4096];
    // Main.java's getFilesDir() is absolute, and game_romfs_ok takes only an absolute one.
    if (realpath(g_files, abs_files) != nullptr && strlen(abs_files) < sizeof g_files)
      memcpy(g_files, abs_files, strlen(abs_files) + 1);
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    snprintf(spec, sizeof spec, "%s/game/romfs.bin:0:2048", g_files);
    snprintf(game, sizeof game, "%s/game", g_files);
    mkdir(game, 0700);
    {
      const int from = fake::log_count();
      Args a;
      a.image = "";
      a.lever = 8;  // this port's default is 0; an explicit guest lever passes through
      a.game_romfs = spec;
      start(a);
      const char* g = fake::log_wait("guest started:", 5000, from);
      check(g != nullptr && strstr(g, spec) != nullptr, "the guest started line lacks the spec");
      check(fake::log_wait("END ok: frames read 5,", 5000, from) != nullptr, "no END ok");
      // The run hands the draw path its log of links in play; it makes no list at its start
      // (Main.java's shaderPrepare does, before the run).
      check(fake::link_log("fragment", 0x0123456789abcdefull, 0xfedcba9876543210ull, 31.3),
            "the run set no log of links in play");
      check(fake::log_wait("shader link in play: fragment glsl 0123456789abcdef file "
                           "fedcba9876543210.bin in 31.3 ms", 2000, from) != nullptr,
            "a link in play was not logged with its keys and time");
      check(fake::log_lines("shader list:") == 0, "the run made the list at its start");
      stop();
      const char* text = slurp(log);
      char line[1400];
      snprintf(line, sizeof line, "fake guest: romfs %s\n", spec);
      check(strstr(text, line) != nullptr, "the guest's --romfs is not files/game/romfs.bin");
      check(strstr(text, "fake guest: code.elf, 5 frames") != nullptr,
            "the guest's image is not files/game/code.elf");
      check(strstr(text, "fake guest: lever 8\n") != nullptr,
            "an imported game did not pass the guest's lever");
    }
    char other[1300], offset[1300], zero[1300], evil[1300];
    snprintf(other, sizeof other, "/data/local/tmp/game/romfs.bin:0:2048");
    snprintf(offset, sizeof offset, "%s/game/romfs.bin:4096:2048", g_files);
    snprintf(zero, sizeof zero, "%s/game/romfs.bin:0:0", g_files);
    snprintf(evil, sizeof evil, "%s/game/romfs.bin.part:0:2048", g_files);
    struct { const char* spec; const char* image; const char* romfs; } bad[] = {
        {other, "", ""}, {offset, "", ""}, {zero, "", ""}, {evil, "", ""},
        {spec, "frames", ""}, {spec, "", "game.cci:1:2"},
    };
    for (const auto& b : bad) {
      const int from = fake::log_count();
      Args a;
      a.image = b.image;
      a.romfs = b.romfs;
      a.game_romfs = b.spec;
      start(a);
      const char* end = fake::log_wait("END ", 5000, from);
      if (end == nullptr || strstr(end, "the imported RomFS is not the app's own") == nullptr) {
        printf("FAIL imported %s (image \"%s\", romfs \"%s\"): END \"%s\"\n", b.spec,
               b.image, b.romfs, end != nullptr ? end : "(none)");
        ++failures;
      }
      check(fake::log_wait("guest started:", 300, from) == nullptr,
            "a guest was started for a refused imported RomFS");
      stop();
    }
    {
      const int from = fake::log_count();
      Args a;
      a.image = "";
      a.game_romfs = spec;
      a.shared_save = "/storage/emulated/0/Samus-Returns/saves";
      start(a);
      const char* end = fake::log_wait("END ", 5000, from);
      check(end != nullptr &&
                strstr(end, "the save folder Samus-Returns/saves cannot be used") != nullptr,
            "an imported game's shared save folder was refused by its shape");
      stop();
    }
  } else if (strcmp(g_case, "import-stop") == 0) {
    // The import's JNI (app/jni/import.cpp). A stop names its import: a stop for id 5 stops
    // imports 1-5 (here one that has not begun), not import 6, which then runs (a missing ROM:
    // unreadable, no progress). The result is "<kind>\n<size>\n<detail>".
    char rom[1300];
    snprintf(rom, sizeof rom, "%s/no-such.cci", g_files);
    char left[1300];
    for (const char* f : {"romfs.bin", "romfs.bin.part", "code.elf", "code.elf.part"}) {
      snprintf(left, sizeof left, "%s/%s", g_files, f);
      put_file(left, "an earlier import's");
    }
    Java_dev_msr_app_Main_importStop(&g_env, nullptr, 5);
    Java_dev_msr_app_Main_importStop(&g_env, nullptr, 2);  // a late, older stop
    const char* r3 = reinterpret_cast<const char*>(
        Java_dev_msr_app_Main_importGame(&g_env, nullptr, js(rom), js(g_files), 3));
    check(r3 != nullptr && strncmp(r3, "stopped\n0\n", 10) == 0, "import 3 was not stopped by stop 5");
    for (const char* f : {"romfs.bin", "romfs.bin.part", "code.elf", "code.elf.part"}) {
      snprintf(left, sizeof left, "%s/%s", g_files, f);
      check(access(left, F_OK) != 0, "an import stopped before it began left an earlier file");
    }
    const char* r6 = reinterpret_cast<const char*>(
        Java_dev_msr_app_Main_importGame(&g_env, nullptr, js(rom), js(g_files), 6));
    check(r6 != nullptr && strncmp(r6, "unreadable\n0\n", 13) == 0, "import 6 did not run");
    check(Java_dev_msr_app_Main_importDone(&g_env, nullptr) == 0 &&
              Java_dev_msr_app_Main_importTotal(&g_env, nullptr) == 0,
          "a missing ROM reported progress");
  } else if (strcmp(g_case, "shared-save") == 0) {
    // An imported game's save folder in shared storage: a path of another shape, or one without
    // the imported RomFS, ends the start by name and starts no guest; the shape Main.java makes
    // is taken and the folder checked in the run (on the host /storage does not exist, so its
    // making fails by name and no guest starts with another --save-dir). The states and logs
    // paths sit beside the saves; shared_save_dir_at refuses a symlink or a file.
    const char* good = "/storage/emulated/0/Samus-Returns/saves";
    check(shared_save_path_ok(good) && !shared_save_path_ok("/storage/emulated/0/Samus-Returns") &&
              !shared_save_path_ok("/storage/emulated/0/../Samus-Returns/saves") &&
              !shared_save_path_ok("/data/data/dev.msr.app/files/save") &&
              !shared_save_path_ok("/storage//Samus-Returns/saves") &&
              !shared_save_path_ok("/storage/emulated/0/Samus-Returns/saves/"),
          "the shared save path shape check");
    char states[1300], logs[1300];
    check(shared_states_path(good, states, sizeof states) &&
              strcmp(states, "/storage/emulated/0/Samus-Returns/states") == 0 &&
              shared_logs_path(good, logs, sizeof logs) &&
              strcmp(logs, "/storage/emulated/0/Samus-Returns/logs") == 0,
          "states/logs are not beside the saves in Samus-Returns");
    check(!shared_states_path(good, states, 20) && !shared_logs_path(good, logs, 20) &&
              !shared_states_path("/storage/emulated/0/../Samus-Returns/saves", states,
                                  sizeof states) &&
              !shared_logs_path("/data/data/dev.msr.app/files/save", logs, sizeof logs),
          "states/logs accept a small buffer or another path shape");
    char why[160], scratch[1300], target[1400], link[1400], file[1400];
    snprintf(scratch, sizeof scratch, "%s/shared-save", g_files);
    mkdir(scratch, 0700);
    snprintf(target, sizeof target, "%s/real", scratch);
    mkdir(target, 0700);
    snprintf(link, sizeof link, "%s/link", scratch);
    check(symlink(target, link) == 0, "cannot make the shared save symlink");
    snprintf(file, sizeof file, "%s/file", scratch);
    put_file(file, "not a directory\n");
    check(shared_save_dir_at(target, why, sizeof why) && !shared_save_dir_at(link, why, sizeof why) &&
              strstr(why, "symlink") != nullptr && !shared_save_dir_at(file, why, sizeof why),
          "shared_save_dir_at takes a real directory and refuses a symlink or a file");
    char other[1300], spec[1300], abs_files[4096];
    if (realpath(g_files, abs_files) != nullptr && strlen(abs_files) < sizeof g_files)
      memcpy(g_files, abs_files, strlen(abs_files) + 1);
    snprintf(spec, sizeof spec, "%s/game/romfs.bin:0:2048", g_files);
    snprintf(other, sizeof other, "%s/game", g_files);
    mkdir(other, 0700);
    struct {
      const char* path;
      bool imported;
      const char* end;
    } cases[] = {
        {good, false, "not the app's own shared folder"},
        {"/storage/emulated/0/../../data/Samus-Returns/saves", true, "not the app's own shared folder"},
        {"/data/data/dev.msr.app/files/save", true, "not the app's own shared folder"},
        {good, true, "the save folder Samus-Returns/saves cannot be used"},
    };
    for (const auto& c : cases) {
      const int from = fake::log_count();
      Args a;
      a.frames = 0;
      a.quiet = 300;
      a.shared_save = c.path;
      if (c.imported) a.image = "", a.game_romfs = spec;
      start(a);
      const char* end = fake::log_wait("END ", 5000, from);
      if (end == nullptr || strstr(end, c.end) == nullptr) {
        printf("FAIL shared save %s (imported %d): END is \"%s\", not \"%s\"\n", c.path,
               int(c.imported), end != nullptr ? end : "(none)", c.end);
        ++failures;
      }
      check(fake::log_wait("guest started:", 300, from) == nullptr,
            "a guest was started with a refused shared save folder");
      stop();
    }
  } else if (strcmp(g_case, "left-out") == 0 || strcmp(g_case, "pica-stop-frame") == 0) {
// left-out: draws stop in frames 3 (kind 1), 5 (kind 1 again) and 6
// (kind 2); pica-stop-frame: --ei pica_stop_frame 4, the replay's test hook. Built with
// MSR_PLAYER_MODE (t_app_player, the release build's mode) the run plays on to END ok, each
// kind's STOP line once in logcat, one log of it in <files>/logs and one note for the player;
// built without (t_app, the developer build) the first stop ends the run FAIL with the STOP
// text and one end log, as before.
    const bool hook = strcmp(g_case, "pica-stop-frame") == 0;
    Args a;
    a.frames = 20;
    if (hook) {
      a.pica_stop_frame = 4;
    } else {
      fake::draw_stop_at(3, 1);
      fake::draw_stop_at(5, 1);
      fake::draw_stop_at(6, 2);
    }
    const char* first = hook ? "pica: STOP DRAWELEMENTS (0x22F) forced by the test hook pica_stop_frame frame 4"
                             : "pica: STOP fake draw kind 1 frame 3";
    start(a);
    const char* end = fake::log_wait("END ", 10000);
    for (int i = 0; i < 200 && running(); ++i) usleep(10000);
    check(!hook || fake::log_wait("pica: the first draw at or after frame 4 stops (the intent's pica_stop_frame)", 0) != nullptr,
          "the hook's frame is not named in logcat");
// Check: without the intent's extra (Main.java passes 0) the hook is never
// set - in the real session frame 0 would force the run's first draw to stop (replay.h).
    check(hook || fake::log_lines("pica: the first draw at or after frame") == 0,
          "the test hook is set although pica_stop_frame was not passed");
    char path[1400], want[300];
    const int logs = end_logs(path, sizeof path);
#ifdef MSR_PLAYER_MODE
    check(fake::log_wait("player mode: a draw the renderer cannot make is left out", 0) != nullptr,
          "the player's build does not say it is the player's mode");
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not play on to END ok");
    const int kinds = hook ? 1 : 2;
    snprintf(want, sizeof want, "%s (player mode: the draw is left out, the game plays on)", first);
    check(fake::log_lines(want) == 1, "the first kind's STOP line is not in logcat once");
    check(fake::log_lines("pica: STOP fake draw kind 1 frame 5") == 0, "a kind told twice");
    check(hook || fake::log_lines("pica: STOP fake draw kind 2 frame 6 (player mode") == 1,
          "the second kind's STOP line is not in logcat once");
    check(fake::log_lines("note: Part of the picture is missing") == kinds, "not one note per kind");
    check(fake::log_lines("toast: Part of the picture is missing.") == kinds,
          "not one line over the game per kind (the Plus's only sign)");
    char named[1400];
    snprintf(named, sizeof named, "end log: %s/logs/", g_files);
    check(fake::log_lines(named) == kinds && logs == kinds, "not one log per kind");
    const char* text = logs >= 1 ? slurp(path) : "";
    check(strstr(text, "--- the renderer's STOP, left out ---\npica: STOP ") != nullptr &&
              strstr(text, "fake guest: frames") != nullptr,
          "the log has not the guest's log and the STOP line under its heading");
    const char* n = note();
    check(n != nullptr && strstr(n, "Part of the picture is missing") == n && strstr(n, "The log: ") != nullptr,
          "the player's note is not the left-out one with its log");
    check(note() == nullptr, "the note is given twice");
    check(ended() == nullptr || strstr(ended(), "STOP") == nullptr, "the end names a STOP");
#else
    check(fake::log_wait("developer mode: a renderer STOP ends the run", 0) != nullptr,
          "the developer build does not say it is the developer mode");
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 &&
              strstr(end, "ended: a frame did not replay") != nullptr,
          "the run did not end FAIL on the stop");
    check(fake::log_lines(first) == 1, "the STOP line is not in logcat");
    const char* why = ended();
    check(why != nullptr && strstr(why, "The game stopped") == why && strstr(why, first) != nullptr,
          "ended() does not name the stop");
    check(logs == 1 && fake::log_lines("player mode") == 0, "not one end log, or a player's line");
    (void)want;
#endif
    fake::draw_stops_clear();
  } else if (strcmp(g_case, "end-log-refused") == 0 || strcmp(g_case, "end-log-file") == 0) {
// a logs folder that is a symlink (to a directory of ours) or a file: no log
// is written, through it or anywhere, the reason is in logcat, and the run's end is as before
// (END FAIL by name, the player's STOP line without a log).
    char logs[1300], elsewhere[1300];
    snprintf(logs, sizeof logs, "%s/logs", g_files);
    snprintf(elsewhere, sizeof elsewhere, "%s/elsewhere", g_files);
    if (strcmp(g_case, "end-log-refused") == 0) {
      mkdir(elsewhere, 0700);
      check(symlink(elsewhere, logs) == 0, "cannot make the logs symlink");
    } else {
      put_file(logs, "not a folder\n");
    }
    Args a;
    a.image = "stop";
    a.frames = 3;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 && strstr(end, "ended: the guest stopped") != nullptr,
          "the run did not end FAIL as the guest's STOP");
    for (int i = 0; i < 200 && running(); ++i) usleep(10000);
    check(fake::log_wait("end log: not written: ", 0) != nullptr, "no line says the end log was not written");
    check(fake::log_wait("end log: /", 0) == nullptr, "an end log was named");
    const char* why = ended();
    check(why != nullptr && strncmp(why, "The game reached something", 26) == 0 &&
              strstr(why, "The log:") == nullptr &&
              strstr(why, "(SELECT+L3+R3 loads the last state)") != nullptr,
          "the player's line is not the STOP's, without a log");
    DIR* d = opendir(elsewhere);
    int n = 0;
    while (d != nullptr && readdir(d) != nullptr) ++n;
    if (d != nullptr) closedir(d);
    check(n <= 2, "a log was written through the symlinked folder");
    struct stat st;
    check(lstat(logs, &st) == 0 && (strcmp(g_case, "end-log-refused") == 0 ? S_ISLNK(st.st_mode) : S_ISREG(st.st_mode)),
          "the logs symlink or file was replaced");
    stop();
  } else if (strcmp(g_case, "timer-fails") == 0) {
    fake::timer(2);
    Args a;
    a.frames = 40;
    a.profile = 1;
    a.measure = 30; // a window from the first frame shown; the 40 frames end the run before it
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok: frames read 40, published 40,", 37) == 0,
          "the run did not end ok with 40 frames read");
    check(fake::log_lines("GPU timer: TIME_ELAPSED queries per replayed frame") == 1,
          "the timer was not usable at the start");
    check(fake::log_lines("GPU timer: the begin of a TIME_ELAPSED query failed (GL error 0x502)") ==
              1,
          "the refused begin was not named once");
    check(fake::frames_replayed() == 40, "not 40 frames replayed");
  } else if (strcmp(g_case, "measure-pictures") == 0 || strcmp(g_case, "measure-display") == 0) {
    const bool display = strcmp(g_case, "measure-display") == 0;
    if (display) fake::frame_timestamps(2);
    fake::screen_change_every(2);
    Args a;
    a.image = "slow";
    a.frames = 24;
    a.profile = 1;
    a.measure = 2;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    const char* m = fake::log_wait("MEASURE interval 1: ", 0);
    const char* q = fake::log_wait("MEASURE pictures: ", 0);
    unsigned presents = 0, total = 0, b[5] = {};
    check(m != nullptr && sscanf(m, "MEASURE interval 1: %u frames", &presents) == 1,
          "no MEASURE interval line");
    check(q != nullptr && sscanf(q, "MEASURE pictures: %u intervals between presents of a new "
                                    "picture; in refreshes: 1: %u, 2: %u, 3: %u, 4+: %u",
                                 &total, &b[1], &b[2], &b[3], &b[4]) == 5,
          "no MEASURE pictures line");
    printf("%s: %u intervals between presents, %u between new pictures\n", g_case, presents, total);
    check(presents >= 8, "fewer than 8 intervals in the window");
    check(total + 2 >= presents / 2 && total <= presents / 2 + 1,
          "the new pictures' intervals are not about half the presents' intervals");
    check(b[4] == total && total == b[1] + b[2] + b[3] + b[4],
          "not every interval between new pictures in 4+ refreshes");
// one WINDOW line a second of the window, the guest frames read in it (one every
// 150 ms: 6 or 7) and where its time went.
    const char* w = fake::log_wait("WINDOW 1 s: ", 0);
    unsigned from = 0, to = 0, draws = 1;
    check(w != nullptr && sscanf(w, "WINDOW 1 s: guest frames %u-%u", &from, &to) == 2 &&
              strstr(w, "; ms wait ") != nullptr && strstr(w, "longest interval") != nullptr,
          "no WINDOW line for the window's first second");
    check(to >= from + 5 && to <= from + 8, "the WINDOW line's frames are not one second's");
    check(w != nullptr && strstr(w, " draws: arrays ") != nullptr &&
              sscanf(strstr(w, "draw ") + 5, "%*f (%u draws", &draws) == 1,
          "the WINDOW line has no draw parts");
    printf("%s: WINDOW 1 s guest frames %u-%u, %u draws\n", g_case, from, to, draws);
// a measured run watches for texture misses of 50 ms and says how it reads the
// memory counters (the fake has none to read).
    check(fake::log_lines("TEXMISS: texture misses of 50 ms or more logged; the memory counters "
                          "not readable") == 1,
          "no TEXMISS line at the start of a measured run");
// the display's present times.
    if (!display) {
      check(fake::log_lines("MEASURE pictures on the display: no present times") == 1,
            "no line says the present times are missing");
    } else {
      check(fake::log_lines("display clock: EGL_ANDROID_get_frame_timestamps yes") == 1 &&
                fake::log_lines("display clock: the top screen's present times collected") == 1,
            "the run does not say it collects the present times");
      static const char* const kScreens[] = {"top", "bottom"};
      for (const char* screen : kScreens) {
        char prefix[80];
        snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
        const char* d = fake::log_wait(prefix, 0);
        unsigned n = 0, c[5] = {}, same = 9, never = 9, lost = 9;
        double off = 9;
        check(d != nullptr &&
                  sscanf(d + strlen(prefix), "%u intervals between new pictures shown; in "
                         "refreshes: 1: %u, 2: %u, 3: %u, 4+: %u; in the same refresh %u, never "
                         "shown %u, present time lost %u; the largest distance of an interval "
                         "from whole refreshes %lf ms", &n, &c[1], &c[2], &c[3], &c[4], &same,
                         &never, &lost, &off) == 9,
              "no MEASURE pictures on the display line");
        printf("%s: %s %u intervals: 3: %u, 4+: %u\n", g_case, screen, n, c[3], c[4]);
        check(n + 2 >= total && n <= total, "not about as many display intervals as new pictures");
// Pictures 300 ms (18 refreshes) apart, every second pair 16 refreshes late: the short
// intervals 2 (3 with a refresh of the guest's jitter), every other 4+.
        check(c[1] == 0 && c[2] + c[3] >= 1 && c[2] + c[3] <= n / 2 + 1 && c[4] >= 1 &&
                  c[1] + c[2] + c[3] + c[4] == n,
              "the display's intervals are not some of 2-3 refreshes and the rest 4+");
        check(same == 0 && never == 0 && lost == 0, "a picture counted as not shown or lost");
        check(off < 0.01, "the fake display's present times are off its refresh grid");
      }
    }
  } else if (strcmp(g_case, "present-queue") == 0) {
// A refresh of 16.67 ms; the compositor's next composition 10 ms from now, 8 ms before its
// refresh E: E = now + 18 ms is the first refresh a picture swapped now can reach.
    const int64_t P = 16666667, now = 1000 * P, D = now + 10000000, L = 8000000, E = D + L;
// The margin: 4 ms (app.cpp kQueueMarginNs, the default) unless a case gives another
// (the margin of --ei native 2 is queue_margin's).
    struct C {
      const char* what;
      int64_t last, now, deadline, latency, period, want, margin = 4000000;
    };
    const C cases[] = {
        {"the first picture: the first refresh it can reach", 0, now, D, L, P, E},
        {"the composition 3 ms away (inside the 4 ms margin): the one after", 0, now,
         now + 3000000, L, P, now + 3000000 + P + L},
        {"the composition exactly 4 ms away: that one", 0, now, now + 4000000, L, P,
         now + 4000000 + L},
        {"a deadline 3 periods in the past: advanced to the next after the margin", 0, now,
         now - 3 * P + 10000000, L, P, now + 10000000 + L},
        {"the last queued 2 refreshes before E: E (the cadence)", E - 2 * P, now, D, L, P, E},
        {"the last queued 1 refresh before E: E + 1", E - P, now, D, L, P, E + P},
        {"the last queued for E: E + 2", E, now, D, L, P, E + 2 * P},
        {"late, the last 3 refreshes before E: E, the cadence from there", E - 3 * P, now, D, L,
         P, E},
        {"late by many refreshes: E", E - 40 * P, now, D, L, P, E},
        {"early, the last at E + 1: E + 2 (one refresh after it, at most one waits)", E + P, now,
         D, L, P, E + 2 * P},
        {"early, the last at E + 2: E + 3", E + 2 * P, now, D, L, P, E + 3 * P},
        {"the last 3 ms off the grid after E - 2: E", E - 2 * P + 3000000, now, D, L, P, E},
        {"the last 3 ms off the grid before E - 1: E + 1", E - P - 3000000, now, D, L, P, E + P},
        {"the last 7 ms off the grid before E - 2: E", E - 2 * P - 7000000, now, D, L, P, E},
        {"no period: not queued", E - 2 * P, now, D, L, 0, 0},
        {"margin 14 ms, the composition 10 ms away: the one after", 0, now, D, L, P, E + P,
         14000000},
        {"margin 14 ms, the composition exactly 14 ms away: that one", 0, now, now + 14000000, L,
         P, now + 14000000 + L, 14000000},
        {"margin 14 ms, the last queued 2 refreshes before E + 1: E + 1 (the cadence)",
         E - P, now, D, L, P, E + P, 14000000},
        {"margin 20 ms (beyond a period), the composition 3 ms away: two after", 0, now,
         now + 3000000, L, P, now + 3000000 + 2 * P + L, 20000000},
        {"margin 0, the composition now: that one", 0, now, now, L, P, now + L, 0},
    };
    check(picture_margin(0, true, 16650000) == 11100000 &&
              picture_margin(1, true, 16650000) == 24975000 &&
              picture_margin(2, true, 16650000) == 24975000 &&
              picture_margin(0, true, 5000000) == queue_margin(0) &&
              picture_margin(0, false, 16650000) == queue_margin(0) &&
              picture_margin(2, false, 16650000) == queue_margin(2),
          "top pair margin, scaled margin or unpaired minimum");
    check(queue_margin(0) == 4000000 && queue_margin(1) == 4000000 && queue_margin(3) == 4000000 &&
              queue_margin(2) == 11000000,
          "the queue margin is not 4 ms except 11 ms at --ei native 2");
    int n = 0;
    for (const C& c : cases) {
      ++n;
      const int64_t got = picture_refresh(c.last, c.now, c.deadline, c.latency, c.period, 2, c.margin);
      if (got == c.want) continue;
      char what[240];
      snprintf(what, sizeof what, "%s: refresh %+.3f ms from E, want %+.3f", c.what,
               double(got - E) / 1e6, double(c.want - E) / 1e6);
      check(false, what);
    }
// with the guest's divider lever (bit 2) every VBlank is a picture, queued
// one refresh after the last; without it (any other bit, none) two.
    const C one[] = {
        {"spacing 1, the first picture: E", 0, now, D, L, P, E},
        {"spacing 1, the last queued 1 refresh before E: E (the cadence)", E - P, now, D, L, P, E},
        {"spacing 1, the last queued for E: E + 1", E, now, D, L, P, E + P},
        {"spacing 1, late, the last 3 refreshes before E: E", E - 3 * P, now, D, L, P, E},
        {"spacing 1, early, the last at E + 2: E + 3 (at most one waits)", E + 2 * P, now, D, L, P,
         E + 3 * P},
    };
    for (const C& c : one) {
      ++n;
      const int64_t got = picture_refresh(c.last, c.now, c.deadline, c.latency, c.period, 1, c.margin);
      if (got == c.want) continue;
      char what[240];
      snprintf(what, sizeof what, "%s: refresh %+.3f ms from E, want %+.3f", c.what,
               double(got - E) / 1e6, double(c.want - E) / 1e6);
      check(false, what);
    }
    check(picture_spacing(0) == 2 && picture_spacing(1) == 2 && picture_spacing(4) == 1 &&
              picture_spacing(5) == 1 && picture_spacing(8) == 2,
          "the picture spacing does not follow the guest's divider lever (bit 2) alone");
// Start::pace 1: the spacing is the picture's distance in guest VBlanks from the one queued
// before it, 1 to 3; 0 (the same frame) and 4 or more (a load pause) keep the cadence's.
    check(vblank_spacing(2, 1) == 1 && vblank_spacing(2, 2) == 2 && vblank_spacing(2, 3) == 3 &&
              vblank_spacing(2, 0) == 2 && vblank_spacing(2, 4) == 2 && vblank_spacing(2, -1) == 2 &&
              vblank_spacing(1, 3) == 3 && vblank_spacing(1, 7) == 1,
          "the spacing by guest VBlanks is not the distance from 1 to 3, else the cadence's");
// A picture 3 VBlanks after the last, ready in time for 2: queued 3 after it, not 2.
    {
      ++n;
      const int64_t got = picture_refresh(E - 2 * P, now, D, L, P, vblank_spacing(2, 3), 4000000);
      check(got == E + P, "pace 1: a picture 3 guest VBlanks after the last, ready for 2, is not "
                          "queued 3 refreshes after it");
    }
    printf("present-queue: %d cases\n", n);
  } else if (strcmp(g_case, "present-queue-run") == 0) {
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::log_lines("present: new pictures queued two refreshes apart on the display's "
                          "clock") == 1,
          "the run does not say it queues new pictures");
    check(fake::log_lines("display clock: the top screen's compositor timing used") == 1 &&
              fake::log_lines("display clock: the bottom screen's compositor timing used") == 1,
          "the run does not use both screens' compositor timing");
// Every presentation time half a period before a refresh of the fake display; per screen
// (the presents alternate top, bottom) each at least two refreshes after the one before.
    static int64_t t[4096];
    const int n = fake::presentation_times(t, 4096);
    const int64_t P = 16666667;
    int off = 0, close = 0;
    for (int i = 0; i < n && i < 4096; ++i) {
      if ((t[i] + P / 2) % P != 0) ++off;
      if (i >= 2 && t[i] - t[i - 2] < 2 * P) ++close;
    }
    printf("%s: %d presentation times, %d off the refreshes, %d less than 2 apart\n", g_case, n,
           off, close);
    check(n >= 100, "fewer than 100 presentation times given");
    check(off == 0, "a presentation time is not half a period before a refresh");
    check(close == 0, "a screen's presentation time is less than two refreshes after its last");
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
      const char* d = fake::log_wait(prefix, 0);
      unsigned m = 0, c[5] = {}, same = 9, never = 9, lost = 9, on = 0, later = 9, earlier = 9;
      double og = 9;
      check(d != nullptr &&
                sscanf(d + strlen(prefix), "%u intervals between new pictures shown; in "
                       "refreshes: 1: %u, 2: %u, 3: %u, 4+: %u; in the same refresh %u, never "
                       "shown %u, present time lost %u; the largest distance of an interval "
                       "from whole refreshes %lf ms; queued: at their refresh %u, later %u, "
                       "earlier %u", &m, &c[1], &c[2], &c[3], &c[4], &same, &never, &lost, &og,
                       &on, &later, &earlier) == 12,
            "no MEASURE pictures on the display line with the queued counts");
      printf("%s: %s %u intervals: 1: %u, 2: %u, 3: %u, 4+: %u; at their refresh %u, later %u, "
             "earlier %u\n", g_case, screen, m, c[1], c[2], c[3], c[4], on, later, earlier);
      check(m >= 60, "fewer than 60 new pictures' intervals in the 3 s window");
      check(c[2] * 100 >= m * 95, "fewer than 95 % of the new pictures 2 refreshes apart");
      check(earlier == 0, "a picture shown earlier than queued");
      check(on + later == m + 1 || on + later == m, "not every picture's queued refresh counted");
    }
    check(fake::log_lines("MEASURE gpu done, top: no completion times") == 1 &&
              fake::log_lines("MEASURE gpu done, bottom: no completion times") == 1,
          "a display without completion times does not say so on the gpu done lines");
// The latency of the queued pictures, and the panels' phase: the fake display shows both
// screens on the same refreshes.
    for (const char* screen : kScreens) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE latency, %s: ", screen);
      const char* l = fake::log_wait(prefix, 0);
      unsigned m = 0, on = 0;
      double v[4] = {}, off = 9;
      check(l != nullptr &&
                sscanf(l + strlen(prefix), "%u new pictures; ms to the panel from the swap: p50 "
                       "%lf p95 %lf, from the frame's receive: p50 %lf p95 %lf; present - queued "
                       "refresh of the pictures shown at it: mean %lf ms of %u", &m, &v[0], &v[1],
                       &v[2], &v[3], &off, &on) == 7,
            "no MEASURE latency line with its fields");
      check(m >= 60 && on >= 60 && off == 0.0 && v[0] > 0 && v[2] >= v[0],
            "the latency line's values do not fit the fake display");
    }
    double phase = 9, low = 9, high = 9;
    unsigned pairs = 0;
    const char* pl = fake::log_wait("MEASURE panels: ", 0);
    check(pl != nullptr &&
              sscanf(pl, "MEASURE panels: the bottom screen's presents are %lf ms after the "
                     "top's, modulo the refresh (mean of %u; from %lf to %lf ms)", &phase, &pairs,
                     &low, &high) == 4,
          "no MEASURE panels line with its fields");
    check(pairs >= 60 && phase > -0.05 && phase < 0.05 && low > -0.05 && high < 0.05,
          "the panels' phase is not 0 on a display that shows both on the same refreshes");
  } else if (strcmp(g_case, "present-queue-vsync") == 0 ||
             strcmp(g_case, "present-queue-vsync-resume") == 0) {
// No compositor timing from EGL (the Vulkan build): the deadlines are the choreographer's, the
// period the swapchain's, and the present times come late. The fake choreographer's timelines
// are the fake display's refreshes, so the queue is as with the compositor's times; -resume:
// the screens leave for longer than a timeline lasts (vsync::kStaleNs) and come back.
    const bool again = strcmp(g_case, "present-queue-vsync-resume") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::late_times(4);
    fake::choreographer(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    static int64_t t[4096];
    int before = 0;
    start(a);
    if (again) {
      check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
      usleep(300000);
      int at = 0;
      pause_run();
      check(fake::log_wait("PAUSE after frame ", 1000, at, &at) != nullptr, "the run did not pause");
      usleep(400000);
      before = fake::presentation_times(t, 4096);
      resume();
      check(fake::log_wait("RESUME after ", 1000, at, &at) != nullptr, "the run did not resume");
    }
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::log_lines("display clock: deadlines and present times from the app's "
                          "choreographer") == 1,
          "the run does not say its deadlines are the choreographer's");
    check(fake::log_lines("present: new pictures queued two refreshes apart on the display's "
                          "clock") == 1,
          "the run does not say it queues new pictures");
    const int surfaces = again ? 2 : 1;
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      char line[160];
      snprintf(line, sizeof line, "display clock: the %s screen's compositor timing used: interval "
               "16.667 ms, composite to present 8.000 ms", screen);
      check(fake::log_lines(line) == surfaces,
            "a screen's surface does not use the choreographer's timing");
    }
    const int64_t P = 16666667;
    const int n = fake::presentation_times(t, 4096);
    int off = 0, close = 0, caught_up = 0;
    for (int i = 0; i < n && i < 4096; ++i) {
      if ((t[i] + P / 2) % P != 0) ++off;
      if (i < 2 || t[i] - t[i - 2] >= 2 * P) continue;
      // One refresh apart is right only for pictures that pile up behind a late one
      // (picture_refresh: at most one waits): after a resume, or when the host held the run up,
      // which shows as a gap of more than two refreshes among the screen's last few pictures.
      // Never the same or an earlier refresh.
      bool late = again && i >= before && i < before + 20;
      for (int k = i - 2; k >= 2 && k >= i - 8; k -= 2) late |= t[k] - t[k - 2] > 2 * P;
      if (late && t[i] - t[i - 2] >= P) ++caught_up;
      else ++close;
    }
    printf("%s: %d presentation times (%d before the resume), %d off the refreshes, %d less than "
           "2 apart, %d one apart behind a late one\n", g_case, n, before, off, close, caught_up);
    check(again || caught_up <= n / 20, "too many pictures one refresh apart");
    check(n >= 100 && off == 0 && close == 0,
          "not queued on the refreshes, two apart, half a period before");
    if (again) check(before > 0 && n - before >= 50, "not queued again after the resume");
    for (const char* screen : kScreens) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
      const char* d = fake::log_wait(prefix, 0);
      unsigned m = 0, c[5] = {}, same = 9, never = 9, lost = 9, on = 0, later = 9, earlier = 9;
      double og = 9;
      check(d != nullptr &&
                sscanf(d + strlen(prefix), "%u intervals between new pictures shown; in "
                       "refreshes: 1: %u, 2: %u, 3: %u, 4+: %u; in the same refresh %u, never "
                       "shown %u, present time lost %u; the largest distance of an interval "
                       "from whole refreshes %lf ms; queued: at their refresh %u, later %u, "
                       "earlier %u", &m, &c[1], &c[2], &c[3], &c[4], &same, &never, &lost, &og,
                       &on, &later, &earlier) == 12,
            "no MEASURE pictures on the display line with the queued counts");
      check(m >= 60 && c[2] * 100 >= m * 95 && earlier == 0 && on >= 60,
            "the pictures are not shown at the refreshes queued for, two apart");
    }
  } else if (strcmp(g_case, "present-queue-vsync-none") == 0 ||
             strcmp(g_case, "present-queue-vsync-stops") == 0) {
// A choreographer that gives no timeline: said in one line, no deadline is made up, the pictures
// are shown as soon as they are ready. -stops: one that stops calling half a second ahead: from
// kStaleNs after its last callback nothing is queued any more.
    const bool stops = strcmp(g_case, "present-queue-vsync-stops") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    fake::choreographer(stops ? 1 : 2, stops ? 800 : 0);
    start(a);
    static int64_t t[4096];
    if (stops) {
      usleep(1800000);
      const int n = fake::presentation_times(t, 4096), s = fake::swaps();
      usleep(600000);
      check(n > 0, "nothing queued while the choreographer called");
      check(fake::presentation_times(t, 4096) == n, "queued from a timeline that is no longer new");
      check(fake::swaps() - s >= 16, "the pictures stopped with the choreographer");
    }
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    if (!stops) {
      check(fake::presentation_times(t, 4096) == 0, "a presentation time without a deadline");
      check(fake::log_lines("display clock: no frame timeline from the choreographer") == 1 &&
                fake::log_lines("present: new pictures shown as soon as they are ready") == 1,
            "the run does not say it has no deadline");
    }
  } else if (strcmp(g_case, "measure-gpu-margin") == 0 ||
             strcmp(g_case, "measure-gpu-margin-1x") == 0) {
// A presentation time is the composition's start, at least the margin after the swap, plus
// kLatency 8 ms, less half a refresh: 2.67 ms at the 4 ms margin, 9.67 ms at native 2's 11 ms
// (less 1 ms for the swap's delay after the query). Frames complete 26 ms after their swap, so
// at the 4 ms margin some are queued for a composition that starts before (late, the earliest
// one it can reach: its lead is under 9.67 ms in some of them).
    const bool twice = strcmp(g_case, "measure-gpu-margin") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::render_done(26);
    fake::screen_change_every(2);
    Args a;
    a.native = twice ? 2 : 0;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE gpu done, %s: ", screen);
      const char* g = fake::log_wait(prefix, 0);
      unsigned n = 0, late = 9999, queued = 0, unknown = 9;
      double p50 = 0, p95 = 0, max = 0;
      check(g != nullptr &&
                sscanf(g + strlen(prefix), "%u new pictures; ms from the swap to the GPU's "
                       "completion: p50 %lf p95 %lf max %lf; completed after the composition "
                       "queued for %u of %u queued; completion not known %u", &n, &p50, &p95,
                       &max, &late, &queued, &unknown) == 7,
            "no MEASURE gpu done line with its fields");
      printf("%s: %s %u pictures, late %u of %u queued\n", g_case, screen, n, late, queued);
      check(queued > 0, "no picture queued");
    }
    const int under_4 = fake::queue_leads_below(2670000), under_11 = fake::queue_leads_below(9670000);
    printf("%s: leads under 2.67 ms %d, under 9.67 ms %d\n", g_case, under_4, under_11);
    check(under_4 == 0, "a picture queued for a composition less than the 4 ms margin away");
    if (twice)
      check(under_11 == 0, "a picture queued for a composition less than 11 ms away at native 2");
  } else if (strcmp(g_case, "measure-gpu-done") == 0) {
// On the test's clock: the completion is 30 ms after the swap the app timed, and no picture is
// late or in a burst because the host ran a thread late.
    fake::virtual_clock();
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::render_done(30);
    fake::screen_change_every(2);
    Args a;
    a.image = "stepped";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
      const char* d = fake::log_wait(prefix, 0);
      unsigned m = 0, c[5] = {}, same = 9, never = 9, lost = 9, on = 0, later = 9, earlier = 9;
      double og = 9;
      check(d != nullptr &&
                sscanf(d + strlen(prefix), "%u intervals between new pictures shown; in "
                       "refreshes: 1: %u, 2: %u, 3: %u, 4+: %u; in the same refresh %u, never "
                       "shown %u, present time lost %u; the largest distance of an interval "
                       "from whole refreshes %lf ms; queued: at their refresh %u, later %u, "
                       "earlier %u", &m, &c[1], &c[2], &c[3], &c[4], &same, &never, &lost, &og,
                       &on, &later, &earlier) == 12,
            "no MEASURE pictures on the display line with the queued counts");
      snprintf(prefix, sizeof prefix, "MEASURE gpu done, %s: ", screen);
      const char* g = fake::log_wait(prefix, 0);
      unsigned n = 0, late = 9999, queued = 0, unknown = 9;
      double p50 = 0, p95 = 0, max = 0;
      check(g != nullptr &&
                sscanf(g + strlen(prefix), "%u new pictures; ms from the swap to the GPU's "
                       "completion: p50 %lf p95 %lf max %lf; completed after the composition "
                       "queued for %u of %u queued; completion not known %u", &n, &p50, &p95,
                       &max, &late, &queued, &unknown) == 7,
            "no MEASURE gpu done line with its fields");
      printf("%s: %s %u pictures (%u intervals shown), p50 %.1f p95 %.1f max %.3f, late %u of "
             "%u queued, not known %u; shown later than queued %u\n", g_case, screen, n, m, p50,
             p95, max, late, queued, unknown, later);
      check(n == m || n == m + 1, "not every new picture shown has its completion counted");
      check(unknown == 0, "a completion not known");
      check(p50 > 30.05 && p50 < 30.15 && p95 > 30.05 && p95 < 30.15,
            "p50 or p95 not in the 30.0-30.1 ms step");
      check(max >= 30.0 && max < 40.0, "the largest completion not 30 ms after its swap");
      check(queued == n, "not every picture counted as queued");
      check(late * 2 > queued, "not more than half the pictures completed after their composition");
// The fake shows a frame at the first composition after its completion: those completed
// after the composition they were queued for are those shown later than queued.
      check(late == later || late == later + 1,
            "the pictures completed after their composition are not those shown late");
// without the compositor's times, those not supported are named, and
// every picture later than queued is still (a): its check needs the completion only.
      Compositor k;
      check(compositor_line(screen, &k), "no MEASURE compositor line with its fields");
      check(strcmp(k.missing, "latch, first composition start, its GPU finished, last "
                   "composition start") == 0,
            "the compositor times the fake does not support are not named");
      check(k.cause[1] == later && k.undecided == 0 && k.unknown == k.shown,
            "without the compositor's times the late pictures are not all (a)");
    }
  } else if (strcmp(g_case, "queue-phase") == 0) {
// QueuePhase case by case. P a period, T a refresh queued for, G = T -
// P / 2 the presentation time given with it (P odd: G is 8333334 ns after the refresh before T).
    const int64_t P = 16666667, T = 1000 * P, G = T - P / 2;
    constexpr int Z = -QueuePhase::kOffsetMin; // offset[] index of the +0.0 tenth
    int cases = 0;
    const auto want = [&](bool ok, const char* what) {
      ++cases;
      check(ok, what);
    };
    {
      QueuePhase q; // no present known yet: the phase undecided
      q.add(T, G, T, P);
      want(q.offset[Z] == 1, "on time: not in the +0.0 tenth");
      want(q.phase_undecided == 1, "no present known: phase not undecided");
      q.add(T + 2 * P, G + 2 * P, T + 2 * P, P); // T is now a present 1.5 periods before
      want(q.phase[5] == 1, "1.5 periods after a present: not in the 0.5 tenth");
      want(q.presents_n == 2 && q.presents[1] == T + 2 * P, "presents not kept newest last");
    }
    {
      QueuePhase q;
      q.presented(T - 3 * P);
      q.add(T, G, T - 1, P); // 1 ns before its refresh: the -0.1 tenth (floor), on time
      want(q.offset[Z - 1] == 1, "1 ns early: not in the -0.1 tenth");
      want(q.phase[5] == 1, "2.5 periods after a present: not in the 0.5 tenth");
      q.add(T, G, T + P / 2, P); // half a period after: on time (the counters' own rule)
      q.add(T, G, T - P / 2, P); // half a period before: on time
      want(q.early_after_late + q.early_after_not_late + q.early_undecided == 0 &&
               q.late_then_early + q.early_then_late == 0,
           "half a period off judged late or early");
      want(q.offset[Z + 4] == 1 && q.offset[Z - 5] == 1,
           "half a period off not in the +0.4 / -0.5 tenths");
    }
    {
      QueuePhase q; // a present after the given time is passed over
      q.presented(T - P);
      q.presented(T);
      q.add(T, G, T + 2 * P, P); // its predecessor's T is after G: T - P counts (0.5)
      want(q.phase[5] == 1, "a present after the given time not passed over");
      QueuePhase far; // one too far back
      far.presented(G - 4 * P - 1);
      far.add(T, G, T, P);
      want(far.phase_undecided == 1, "a present more than 4 periods back used");
      QueuePhase reach;
      reach.presented(G - 4 * P);
      reach.add(T, G, T, P);
      want(reach.phase[0] == 1, "a present exactly 4 periods back not used");
      QueuePhase at;
      at.presented(G);
      at.add(T, G, T, P);
      want(at.phase[0] == 1, "a present at the given time not used (0.0)");
      QueuePhase last;
      last.presented(G - P + 1);
      last.add(T, G, T, P);
      want(last.phase[9] == 1, "a period less 1 ns after a present: not in the 0.9 tenth");
    }
    {
      QueuePhase q; // clamps
      q.add(T, G, T - 3 * P - 1, P);
      q.add(T, G, T - 3 * P, P);
      q.add(T, G, T + 4 * P - 1, P);
      q.add(T, G, T + 4 * P, P);
      want(q.below == 1 && q.offset[0] == 1 && q.offset[69] == 1 && q.above == 1,
           "the offset's clamps at -3.0 and +4.0 wrong");
    }
    {
// on time; early (after one not late); late (early then late); early (late then early);
// early (after an early one: not late); broken; early (undecided); late (early then late);
// broken; late (no pair)
      QueuePhase q;
      q.add(T, G, T, P);
      q.add(T, G, T - P, P);
      want(q.early_after_not_late == 1, "early after one on time not counted so");
      q.add(T, G, T + P, P);
      want(q.early_then_late == 1, "early then late not a pair");
      q.add(T, G, T - P, P);
      want(q.early_after_late == 1 && q.late_then_early == 1, "late then early not a pair");
      q.add(T, G, T - P, P);
      want(q.early_after_not_late == 2, "early after an early one not 'after one not late'");
      q.broken();
      q.add(T, G, T - P, P);
      want(q.early_undecided == 1, "early after a broken chain not undecided");
      q.add(T, G, T + P, P);
      want(q.early_then_late == 2, "early then late (after a broken chain) not a pair");
      q.broken();
      q.add(T, G, T + P, P);
      want(q.early_then_late == 2 && q.late_then_early == 1, "late after a broken chain a pair");
      want(q.offset[Z + 10] == 3 && q.offset[Z - 10] == 4,
           "late / early not in the +1.0 / -1.0 tenths");
      q.clear();
      want(q.presents_n == QueuePhase::kHistory && q.prev == QueuePhase::kUnknown &&
               q.offset[Z + 10] == 0 && q.early_undecided == 0,
           "clear() did not keep the presents and drop the counts and the picture before");
      q.forget();
      want(q.presents_n == 0, "forget() kept the presents");
    }
    printf("queue-phase: %d checks\n", cases);
  } else if (strcmp(g_case, "measure-phase") == 0 || strcmp(g_case, "measure-phase-off") == 0) {
// the queued run on fake::present_queue(6) (of every 10 queued frames of
// a surface the 9th early, the 10th late, the 11th early by a refresh).
    const bool off = strcmp(g_case, "measure-phase-off") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(6);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = off ? 0 : 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
// Each presentation time half a period before a refresh, with or without --ei profile.
    static int64_t pt[4096];
    const int npt = fake::presentation_times(pt, 4096);
    int off_grid = 0;
    for (int k = 0; k < npt && k < 4096; ++k)
      if ((pt[k] + 16666667 / 2) % 16666667 != 0) ++off_grid;
    printf("%s: %d presentation times, %d off the half refreshes\n", g_case, npt, off_grid);
    check(npt > 100 && off_grid == 0, "presentation times not half a period before a refresh");
    if (off) {
      check(fake::log_lines("MEASURE phase") == 0, "a MEASURE phase line without --ei profile");
      check(fake::timestamp_names_asked() == 0,
            "a frame timestamp other than the present time asked without --ei profile");
    }
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      if (off) break;
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
      const char* d = fake::log_wait(prefix, 0);
      unsigned m = 0, c[5] = {}, same = 9, never = 9, lost = 9, on = 0, later = 9, earlier = 9;
      double og = 9;
      check(d != nullptr &&
                sscanf(d + strlen(prefix), "%u intervals between new pictures shown; in "
                       "refreshes: 1: %u, 2: %u, 3: %u, 4+: %u; in the same refresh %u, never "
                       "shown %u, present time lost %u; the largest distance of an interval "
                       "from whole refreshes %lf ms; queued: at their refresh %u, later %u, "
                       "earlier %u", &m, &c[1], &c[2], &c[3], &c[4], &same, &never, &lost, &og,
                       &on, &later, &earlier) == 12,
            "no MEASURE pictures on the display line with the queued counts");
      Phase f;
      check(phase_line(screen, &f), "no MEASURE phase line with its fields");
      unsigned hi = f.above, lo = f.below, mid = 0, decided = 0;
      for (int k = 0; k < 70; ++k) {
        if (k - 30 >= 5) hi += f.offset[k];
        else if (k - 30 < -5) lo += f.offset[k];
        else mid += f.offset[k];
      }
      for (unsigned v : f.phase) decided += v;
      printf("%s: %s %u shown (display: at %u later %u earlier %u); tenths -1.0 %u +0.0 %u +1.0 "
             "%u, from +0.5 %u, below -0.5 %u; phase 0.5 %u of %u decided, undecided %u; early "
             "after late %u, after not late %u, undecided %u; pairs late-early %u early-late "
             "%u\n", g_case, screen, f.n, on, later, earlier, f.offset[20], f.offset[30],
             f.offset[40], hi, lo, f.phase[5], decided, f.undecided, f.after_late,
             f.after_not_late, f.early_undecided, f.late_early, f.early_late);
      check(f.n == on + later + earlier, "the phase line does not count every queued picture once");
      check(hi == later && lo == earlier && mid == on,
            "the offset's tenths do not split as the display line's at / later / earlier");
      check(f.n >= 80 && earlier * 10 >= f.n && later * 20 >= f.n,
            "fewer than 80 pictures or the fake's early / late ones missing");
      check(decided + f.undecided == f.n && f.phase[5] == decided && f.undecided * 20 <= f.n,
            "presentation times not half a period after a present, or many undecided");
      check(f.after_late + f.after_not_late + f.early_undecided == earlier,
            "the early pictures not each sorted once");
      check(f.after_late * 3 >= earlier && f.after_not_late * 3 >= earlier,
            "the fake's early pictures after a late one / after one on time not both counted");
      check(f.late_early == f.after_late && f.early_late * 3 >= later * 2,
            "the late-early pairs not counted");
    }
  } else if (strcmp(g_case, "late-cause") == 0) {
// A picture queued for refresh T, its composition q = T - L (L the composite-to-present
// latency); times in late_cause's order: completion, latch, first composition start, its GPU
// finished, present; -1 did not occur, -2 pending, -3 not supported.
    const int64_t P = 16666667, L = 8000000, T = 1000 * P, q = T - L, ms = 1000000;
    struct C {
      const char* what;
      int64_t target, t[5];
      int want;
      int64_t delay;
    };
    const C cases[] = {
        {"shown at its refresh: not late", T, {q - ms, q, q, 0, T}, 0, 0},
        {"shown half a period after: not late", T, {q - ms, q, q, 0, T + P / 2}, 0, 0},
        {"not queued", 0, {q - ms, q, q, 0, T + P}, 0, 0},
        {"never shown", T, {q - ms, q, q, 0, -1}, 0, 0},
        {"(a) completed 1 ms after q", T, {q + ms, q + P, q + P, 0, T + P}, 1, ms},
        {"(a) before (b): completed and latched late", T, {q + 3 * ms, q + P, q + P, 0, T + P},
         1, 3 * ms},
        {"(b) completed at q, latched a period later", T, {q, q + P, q + P, 0, T + P}, 2, P},
        {"(b) before (c): latched late, its GPU composition late", T,
         {q - ms, q + P, q + P, T + P + ms, T + 2 * P}, 2, P},
        {"latched half a period after q: in time, (d)", T,
         {q - ms, q + P / 2, q + P / 2, 0, T + P}, 4, P},
        {"(c) latched in time, GPU finished 2 ms after T", T, {q - ms, q, q, T + 2 * ms, T + P},
         3, 2 * ms},
        {"GPU finished at T: in time, (d)", T, {q - ms, q, q, T, T + P}, 4, P},
        {"(d) composed by the display (0), shown a refresh late", T, {q - ms, q, q, 0, T + P}, 4,
         P},
        {"(d) composed by the display (-1)", T, {q - ms, q, q, -1, T + 2 * P}, 4, 2 * P},
        {"(e) latched in time, first composed a period later", T,
         {q - ms, q, q + P, 0, T + P}, 5, P},
        {"undecided: completion not supported", T, {-3, q, q, 0, T + P}, 6, 0},
        {"undecided: completion pending", T, {-2, q, q, 0, T + P}, 6, 0},
        {"undecided: latch not supported", T, {q - ms, -3, q, 0, T + P}, 6, 0},
        {"undecided: GPU finished pending", T, {q - ms, q, q, -2, T + P}, 6, 0},
        {"undecided: GPU finished not supported", T, {q - ms, q, q, -3, T + P}, 6, 0},
        {"undecided: composition start not supported", T, {q - ms, q, -3, 0, T + P}, 6, 0},
        {"(a) needs nothing but the completion", T, {q + ms, -3, -3, -3, T + P}, 1, ms},
    };
    int n = 0;
    for (const C& c : cases) {
      ++n;
      int64_t delay = -7;
      const int got = late_cause(c.target, L, P, c.t, &delay);
      if (got == c.want && delay == c.delay) continue;
      char what[240];
      snprintf(what, sizeof what, "%s: cause %d delay %.3f ms, want %d %.3f", c.what, got,
               double(delay) / 1e6, c.want, double(c.delay) / 1e6);
      check(false, what);
    }
    printf("late-cause: %d cases\n", n);
  } else if (strcmp(g_case, "measure-compositor") == 0 ||
             strcmp(g_case, "measure-compositor-gpu") == 0 ||
             strcmp(g_case, "measure-compositor-display") == 0 ||
             strcmp(g_case, "measure-compositor-off") == 0) {
// the queued run of measure-gpu-done on a fake display with the
// compositor's times. compositor: completion 30 ms after the swap, composed by the display:
// every picture later than queued is (a); -gpu: completion at the swap, a GPU composition
// that ends 5 ms after its refresh and the picture a refresh later: every one (c), 5.0-5.1 ms;
// -display: GPU composition in time (2 ms), the display shows each a refresh later: every one
// (d), 16.6-16.7 ms; -off: the same run without --ei profile: no compositor line.
    const bool gpu = strcmp(g_case, "measure-compositor-gpu") == 0,
               display = strcmp(g_case, "measure-compositor-display") == 0,
               off = strcmp(g_case, "measure-compositor-off") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(display ? 3 : 1);
    fake::render_done(gpu || display ? 0 : 30);
    fake::compositor(gpu ? 3 : display ? 2 : 1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = off ? 0 : 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    if (off) {
      check(fake::log_lines("MEASURE compositor") == 0 &&
                fake::log_lines("display clock: the top screen's compositor times") == 0,
            "compositor times read without --ei profile");
    } else {
      check(fake::log_lines("display clock: the top screen's compositor times: rendering "
                            "complete supported, latch supported, first composition start "
                            "supported, its GPU finished supported, last composition start "
                            "supported") == 1,
            "the top screen's compositor times not all said to be supported");
    }
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      if (off) break;
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
      const char* d = fake::log_wait(prefix, 0);
      unsigned m = 0, c[5] = {}, same = 9, never = 9, lost = 9, on = 0, later = 9, earlier = 9;
      double og = 9;
      check(d != nullptr &&
                sscanf(d + strlen(prefix), "%u intervals between new pictures shown; in "
                       "refreshes: 1: %u, 2: %u, 3: %u, 4+: %u; in the same refresh %u, never "
                       "shown %u, present time lost %u; the largest distance of an interval "
                       "from whole refreshes %lf ms; queued: at their refresh %u, later %u, "
                       "earlier %u", &m, &c[1], &c[2], &c[3], &c[4], &same, &never, &lost, &og,
                       &on, &later, &earlier) == 12,
            "no MEASURE pictures on the display line with the queued counts");
      Compositor k;
      check(compositor_line(screen, &k), "no MEASURE compositor line with its fields");
      printf("%s: %s shown %u (gpu %u display %u unknown %u again %u failed %u), later %u (line "
             "%u): a %u %.1f/%.1f b %u c %u %.1f/%.1f d %u %.1f/%.1f e %u undecided %u; "
             "missing %s\n", g_case, screen, k.shown, k.gpu, k.device, k.unknown, k.again,
             k.failed, later, k.later, k.cause[1], k.p50[1], k.p95[1], k.cause[2], k.cause[3],
             k.p50[3], k.p95[3], k.cause[4], k.p50[4], k.p95[4], k.cause[5], k.undecided,
             k.missing);
      check(strcmp(k.missing, "none") == 0, "a compositor time said to be not supported");
      check(k.shown == m || k.shown == m + 1, "not every new picture shown read");
      check(k.failed == 0 && k.unknown == 0 && k.again == 0, "a read failed or a time unknown");
      check(k.later == later, "the causes do not add up to the pictures later than queued");
      check(k.undecided == 0 && k.cause[5] == 0, "a late picture undecided or (e)");
      check(later * 2 > m, "not more than half the pictures later than queued");
      if (gpu || display) {
        check(k.gpu == k.shown && k.device == 0, "not every picture composed on the GPU");
      } else {
        check(k.device == k.shown && k.gpu == 0, "not every picture composed by the display");
      }
      const int want = gpu ? 3 : display ? 4 : 1;
      check(k.cause[want] == later, "the late pictures are not all of the expected cause");
      if (gpu)
        check(k.p50[3] > 5.05 && k.p50[3] < 5.15 && k.p95[3] > 5.05 && k.p95[3] < 5.15,
              "(c)'s delay not in the 5.0-5.1 ms step");
      if (display)
        check(k.p50[4] > 16.65 && k.p50[4] < 16.75 && k.p95[4] > 16.65 && k.p95[4] < 16.75,
              "(d)'s delay not in the 16.6-16.7 ms step");
    }
  } else if (strcmp(g_case, "egl-ext-order") == 0) {
// The display clock's EGL extension calls in main's order (DisplayClock::open and
// surface): the entry points looked up as get_frame_timestamps'
// four, then eglPresentationTimeANDROID; per surface eglSurfaceAttrib(EGL_TIMESTAMPS_ANDROID)
// first, then the supported queries - the display present time, the rendering complete
// (--ei profile), the six compositor names in late_cause's order - and then the compositor's
// timing of the three names, before the surface's first presentation time or frame id.
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::render_done(0);
    fake::compositor(1);
    Args a;
    a.image = "paced";
    a.frames = 20;
    a.profile = 1;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    static const char* const kLookups[] = {
        "P eglGetNextFrameIdANDROID", "P eglGetFrameTimestampsANDROID",
        "P eglGetFrameTimestampSupportedANDROID", "P eglGetCompositorTimingANDROID",
        "P eglPresentationTimeANDROID"};
    static const char* const kSetup[] = {"A %d 3430", "S %d 343a", "S %d 3435", "S %d 3435",
                                         "S %d 3436", "S %d 3437", "S %d 3439", "S %d 343a",
                                         "S %d 3438", "C %d 3431 3432 3433"};
    constexpr int kLookupCount = int(sizeof kLookups / sizeof kLookups[0]);
    constexpr int kSetupCount = int(sizeof kSetup / sizeof kSetup[0]);
    const int n = fake::egl_ext_calls();
    char line[160];
    for (int k = 0; k < kLookupCount; ++k) {
      const bool got = fake::egl_ext_call(k, line, sizeof line);
      if (!got || strcmp(line, kLookups[k]) != 0) {
        printf("%s: lookup %d is \"%s\", wanted \"%s\"\n", g_case, k, got ? line : "-",
               kLookups[k]);
        check(false, "the entry points not looked up in main's order");
        break;
      }
    }
    for (int sid = 0; sid < 2; ++sid) {
// Surface sid's calls, up to its first presentation time, frame id or frame times.
      int step = 0;
      for (int j = kLookupCount; j < n && step < kSetupCount; ++j) {
        int who = -1;
        if (!fake::egl_ext_call(j, line, sizeof line) || line[0] == 'P' ||
            sscanf(line + 1, " %d", &who) != 1 || who != sid)
          continue;
        if (line[0] == 'T' || line[0] == 'N' || line[0] == 'F') break;
        char want[40];
        snprintf(want, sizeof want, kSetup[step], sid);
        if (strcmp(line, want) != 0) {
          printf("%s: surface %d's call %d is \"%s\", wanted \"%s\"\n", g_case, sid, step, line,
                 want);
          break;
        }
        ++step;
      }
      check(step == kSetupCount,
            "a surface's extension calls not in main's order before its first frame");
    }
  } else if (strcmp(g_case, "refused-extra") == 0) {
// A name longer than its buffer (the image, 256 bytes) is refused by name, no run starts,
// and the two windows the start took are released.
    static char longname[400];
    memset(longname, 'a', sizeof longname - 1);
    Args a;
    a.image = longname;
    check(start(a) == 0, "a start with a 399-byte image name was not refused");
    check(fake::log_lines("FAIL an extra or a directory name is longer than 255 bytes: ") == 1,
          "the refusal not logged by name");
    check(fake::log_lines("guest started:") == 0, "a guest started");
    check_released("after the refused start");
// The packaged APK extras are refused by name: this port has no packaged game.
    auto refused = [&](const char* what, auto set) {
      const int from = fake::log_count();
      Args r;
      set(r);
      check(start(r) == 0, what);
      char want[240];
      snprintf(want, sizeof want, "FAIL %s is not supported in this build: the start is refused", what);
      const char* l = fake::log_wait("FAIL ", 0, from);
      check(l != nullptr && strcmp(l, want) == 0, "the refusal is not logged by name");
      check(fake::log_wait("guest started:", 100, from) == nullptr, "a guest started");
      check_released("after a refused extra");
    };
    refused("the packaged RomFS extra (apk_romfs)",
            [](Args& r) { r.apk_romfs = "/data/app/base.apk:0:1"; });
    refused("the packaged source directory (source_dir)",
            [](Args& r) { r.source_dir = "/data/app/base.apk"; });
  } else if (strcmp(g_case, "resume-unpaused") == 0) {
// Resume of a run that is not paused takes no windows: after the run's stop nothing is left.
    Args a;
    a.image = "slow";
    a.frames = 20;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    resume();
    check(fake::log_lines("resume: run") == 0, "a resume of a run that is not paused logged");
    stop();
    check_released("after the stop of a run resumed unpaused");
  } else if (strcmp(g_case, "present-queue-early") == 0 ||
             strcmp(g_case, "present-queue-late") == 0) {
// The MEASURE line's queued counts show a display that does not keep the queued refresh; a display that does not keep the queued refresh must show in them.
    const bool early = strcmp(g_case, "present-queue-early") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(early ? 2 : 3);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 300;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 2;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    static const char* const kScreens[] = {"top", "bottom"};
    for (const char* screen : kScreens) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", screen);
      const char* d = fake::log_wait(prefix, 0);
      const char* q = d != nullptr ? strstr(d, "; queued: ") : nullptr;
      unsigned m = 0, on = 9, later = 9, earlier = 9;
      check(d != nullptr && q != nullptr && sscanf(d + strlen(prefix), "%u", &m) == 1 &&
                sscanf(q, "; queued: at their refresh %u, later %u, earlier %u", &on, &later,
                       &earlier) == 3,
            "no MEASURE pictures on the display line with the queued counts");
      printf("%s: %s %u intervals; at their refresh %u, later %u, earlier %u\n", g_case, screen, m,
             on, later, earlier);
      check(m >= 40, "fewer than 40 new pictures' intervals in the 2 s window");
      if (early) {
        check(earlier * 10 >= m, "fewer than a tenth of the pictures counted earlier than queued "
                                 "on a display that ignores the presentation times");
        check(later == 0, "a picture counted later than queued on a display that shows it early");
      } else {
        check(later >= m, "not every picture counted later than queued on a display that shows "
                          "each a refresh late");
        check(on == 0 && earlier == 0, "a picture shown a refresh late counted at its refresh or "
                                       "earlier");
      }
    }
  } else if (strcmp(g_case, "measure-ontime") == 0) {
// The queued display of present-queue-run, but every 20th
// picture of a surface two refreshes late, and the game drawing nothing for 20 frames (a load
// pause) in the window.
    fake::frame_timestamps(1);
    fake::present_queue(5);
    fake::screen_change_every(2);
    fake::screen_pause(150, 20);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
// The WINDOW lines' counts, summed per screen: on time, late, 2+, early, pauses.
    unsigned long long sum[2][5] = {};
    int windows = 0;
    for (int i = 0;; ++i) {
      const char* w = fake::log_line(i);
      if (w == nullptr) break;
      if (strncmp(w, "WINDOW ", 7) != 0) continue;
      ++windows;
      const char* d = strstr(w, "; on the display top: ");
      unsigned long long v[2][5] = {};
      check(d != nullptr &&
                sscanf(d, "; on the display top: on time %llu, late %llu (2+ %llu), early %llu, "
                          "load pauses %llu; bottom: on time %llu, late %llu (2+ %llu), early "
                          "%llu, load pauses %llu", &v[0][0], &v[0][1], &v[0][2], &v[0][3],
                       &v[0][4], &v[1][0], &v[1][1], &v[1][2], &v[1][3], &v[1][4]) == 10,
            "a WINDOW line without the display's on-time counts");
      for (int s = 0; s < 2; ++s)
        for (int f = 0; f < 5; ++f) sum[s][f] += v[s][f];
    }
    printf("%s: %d WINDOW lines\n", g_case, windows);
// (cbtime.h): the sink's callback times on every WINDOW line and over the window.
    int with_cb = 0;
    for (int i = 0; fake::log_line(i) != nullptr; ++i)
      if (strncmp(fake::log_line(i), "WINDOW ", 7) == 0 &&
          strstr(fake::log_line(i), "; audio callback us p50 ") != nullptr)
        ++with_cb;
    const char* au = fake::log_wait("MEASURE audio over the window", 0);
    check(with_cb == windows && au != nullptr &&
              strstr(au, "; the data callback: p50 ") != nullptr,
          "the audio callback's times missing from a WINDOW or the MEASURE audio line");
// Two whole seconds at least, then the last part (the window's end may come before the third
// second's line: then the last part is that second).
    check(windows >= 3, "fewer than 3 WINDOW lines for a 3 s window (the seconds and the last part)");
    static const char* const kScreens[] = {"top", "bottom"};
    for (int s = 0; s < 2; ++s) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", kScreens[s]);
      const char* d = fake::log_wait(prefix, 0);
      unsigned long long m = 0, c[5] = {}, same = 9, never = 9, lost = 9, on = 0, later = 0,
                         earlier = 0, v[5] = {};
      double og = 9, share = 0;
      check(d != nullptr &&
                sscanf(d + strlen(prefix), "%llu intervals between new pictures shown; in "
                       "refreshes: 1: %llu, 2: %llu, 3: %llu, 4+: %llu; in the same refresh %llu, "
                       "never shown %llu, present time lost %llu; the largest distance of an "
                       "interval from whole refreshes %lf ms; queued: at their refresh %llu, "
                       "later %llu, earlier %llu; against the guest's VBlanks: on time %llu, late "
                       "%llu (by 2 or more refreshes %llu), early %llu, load pauses %llu (left "
                       "out); on time %lf %%", &m, &c[1], &c[2], &c[3], &c[4], &same, &never,
                       &lost, &og, &on, &later, &earlier, &v[0], &v[1], &v[2], &v[3], &v[4],
                       &share) == 18,
            "no MEASURE pictures on the display line with the on-time counts");
      printf("%s: %s %llu intervals (same refresh %llu): on time %llu, late %llu (2+ %llu), early "
             "%llu, pauses %llu, %.2f %%\n", g_case, kScreens[s], m, same, v[0], v[1], v[2], v[3],
             v[4], share);
      check(v[0] + v[1] + v[3] + v[4] == m + same,
            "the on-time counts do not add up to the intervals between new pictures");
      check(v[4] == 1, "not one load pause for the 20 frames the game drew nothing");
      check(v[2] >= 3 && v[2] <= v[1], "fewer than 3 pictures 2+ refreshes late (one in 20)");
      check(v[3] >= 3, "the pictures after the late ones not counted early");
      check(v[0] * 100 >= (v[0] + v[1] + v[3]) * 80, "fewer than 80 % on time");
      check(share > 80.0 && share < 100.0 &&
                fabs(share - 100.0 * double(v[0]) / double(v[0] + v[1] + v[3])) < 0.01,
            "the on-time share is not on time / (on time + late + early)");
      for (int f = 0; f < 5; ++f)
        check(sum[s][f] == v[f], "the WINDOW lines' counts do not add up to the MEASURE line's");
    }
  } else if (strcmp(g_case, "measure-late") == 0) {
    fake::frame_timestamps(1);
    fake::present_queue(5);
    fake::screen_change_every(2);
    fake::screen_pause(150, 20);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    const bool schedstat = access("/proc/self/schedstat", R_OK) == 0;
    check(fake::log_wait(schedstat ? "LATE: run-queue waits read from schedstat"
                                   : "LATE: run-queue waits not readable", 0) != nullptr,
          "no line saying whether the run-queue waits are read");
    { // the window's origin on CLOCK_MONOTONIC, for lining up a system trace
      const char* o = fake::log_wait("LATE: window origin ", 0);
      unsigned long long ns = 0;
      check(o != nullptr && sscanf(o, "LATE: window origin %llu ns CLOCK_MONOTONIC", &ns) == 1 &&
                ns > 0,
            "no LATE line with the window's origin on CLOCK_MONOTONIC");
    }
    static const char* const kScreens[]= {"top", "bottom"};
    for (int sc = 0; sc < 2; ++sc) {
      char prefix[80];
      snprintf(prefix, sizeof prefix, "MEASURE pictures on the display, %s: ", kScreens[sc]);
      const char* d = fake::log_wait(prefix, 0);
      const char* v = d != nullptr ? strstr(d, "against the guest's VBlanks: on time ") : nullptr;
      unsigned on = 0, late = 0;
      check(v != nullptr && sscanf(v, "against the guest's VBlanks: on time %u, late %u", &on,
                                   &late) == 2,
            "no MEASURE line with the late count");
      snprintf(prefix, sizeof prefix, "LATE %s frame ", kScreens[sc]);
      unsigned lines = 0, bad = 0, before = 0;
      for (int i = 0; fake::log_line(i) != nullptr; ++i) {
        const char* l = fake::log_line(i);
        if (strncmp(l, prefix, strlen(prefix)) != 0) continue;
        ++lines;
        unsigned frame = 0, threads = 0;
        long long by = 0;
        unsigned long long queries = 0;
        double at, pub, due, lat, shown, parse, draw, rest, present, swap, buffer, qwait, render,
            main, all;
        const int n = sscanf(
            l + strlen(prefix),
            "%u at %lf s: %lld refreshes late; ms from the app's receive: publish %lf, due %lf, "
            "composite-to-present %lf, shown %lf; in the interval: parse %lf draw %lf replay rest "
            "%lf present %lf swap %lf buffer wait %lf ms; count-path queries %llu wait %lf ms; "
            "runnable-waiting render %lf guest main %lf guest all %lf ms (%u threads)",
            &frame, &at, &by, &pub, &due, &lat, &shown, &parse, &draw, &rest, &present, &swap,
            &buffer, &queries, &qwait, &render, &main, &all, &threads);
        bool ok = n == 19 && at >= 0 && at < 5 && by >= 1 && pub <= 0 && pub > -1000 &&
                  shown - due >= double(by) * 16.6 && queries >= 1 &&
                  fabs(qwait - 0.1 * double(queries)) < 0.01 && present >= 0 && swap >= 0 &&
                  buffer >= 0;
        if (n == 19 && pub < 0) ++before; // the guest's time, not the receive
// each LATE line ends with when its refresh was chosen, the margin, the
// refresh against its due one and the cause (ontime.h why_late), the margin the run's.
        {
          const char* q = strstr(l, "threads); queued ");
          double qd = 0, margin = 0, rel = 0;
          char cause[16] = {};
          const bool tail = q != nullptr &&
                            sscanf(q, "threads); queued %lf ms, margin %lf ms, queued for due %lf "
                                      "refreshes; cause %15s", &qd, &margin, &rel, cause) == 4;
          bool known = false;
          for (int w = 0; w <= ontime::kWhyRender; ++w)
            known = known || strcmp(cause, ontime::why_name(ontime::Why(w))) == 0;
          ok = ok && tail && known && (fabs(margin - 4.0) < 1e-9 || fabs(margin - 11.0) < 1e-9);
        }
        if (schedstat) ok = ok && render >= 0 && main >= 0 && all >= main && threads >= 1;
        else ok = ok && render == -1 && main == -1 && all == -1;
        if (!ok) {
          ++bad;
          printf("%s: a LATE line off (%d fields): %s\n", g_case, n, l);
        }
      }
      printf("%s: %s %u late, %u LATE lines\n", g_case, kScreens[sc], late, lines);
      check(late >= 3, "fewer than 3 late pictures on a screen");
      check(lines == late, "not one LATE line per late picture");
      check(bad == 0, "a LATE line without its fields or with values off");
// A publish 0.000 ms from the receive on every line is the receive's own
// time (a frame is published before the app's wait for it returns, most by far more than 1 us).
      check(before >= 1, "no LATE line's publish before the app's receive");
    }
  } else if (strcmp(g_case, "measure-refresh") == 0) {
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 400;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 3;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    int whole = 0, good = 0;
    for (int i = 0; fake::log_line(i) != nullptr; ++i) {
      const char* w = fake::log_line(i);
      unsigned label = 0;
      if (strncmp(w, "WINDOW ", 7) != 0 || sscanf(w, "WINDOW %u s:", &label) != 1) continue;
      const char* r = strstr(w, "; display refresh top ");
      double top = 0, bottom = 0, vb = 0;
      unsigned long long nt = 0, nb = 0;
      unsigned nv = 0;
      const bool read = r != nullptr && sscanf(r, "; display refresh top %lf ms (%llu), bottom %lf "
                                                  "ms (%llu); guest VBlanks %lf a second (%u)",
                                               &top, &nt, &bottom, &nb, &vb, &nv) == 6;
      check(read, "a WINDOW line without the refresh periods and the guest's VBlanks");
      printf("%s: WINDOW %u s: top %.5f ms (%llu), bottom %.5f ms (%llu), VBlanks %.2f (%u)\n",
             g_case, label, top, nt, bottom, nb, vb, nv);
      if (strstr(w, "WINDOW 1 s:") == w || strstr(w, "WINDOW 2 s:") == w) {
        ++whole;
        if (read && fabs(top - 16.66667) < 0.001 && fabs(bottom - 16.66667) < 0.001 && nt >= 30 &&
            nb >= 30 && vb > 55 && vb < 65 && nv >= 50)
          ++good;
      }
    }
    check(whole == 2, "not two whole seconds' WINDOW lines");
    check(good == whole, "a whole second's refresh period or VBlank rate is off");
  } else if (strcmp(g_case, "late-unmeasured") == 0) {
    fake::frame_timestamps(1);
    fake::present_queue(5);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 240;
    a.skip = 4;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no frame shown");
    counter_input();
    check(fake::log_wait("counter: shown", 2000) != nullptr, "R3 did not show the counter");
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::scissor_clears() > 0, "the counter drew nothing: no present time was collected");
    check(fake::log_lines("LATE") == 0, "a LATE line in a run without --ei profile");
  } else if (strcmp(g_case, "measure-partial") == 0) {
// A route that ends inside the measure window still
// prints the window's numbers, for the part measured.
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 150;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 0;
    a.measure = 20;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    const char* early = fake::log_wait("MEASURE window ended early: the run ended ", 0);
    double part = 0;
    int window = 0;
    check(early != nullptr &&
              sscanf(early, "MEASURE window ended early: the run ended %lf s into the %d s window",
                     &part, &window) == 2 && window == 20 && part > 1.5 && part < 4.0,
          "no line says the window ended early, after the 2.5 s of the route");
    const char* m = fake::log_wait("MEASURE interval 1: ", 0);
    unsigned n = 0;
    int secs = -1;
    check(m != nullptr && sscanf(m, "MEASURE interval 1: %u frames in %d s", &n, &secs) == 2 &&
              n >= 30 && secs == int(part),
          "no MEASURE interval line for the part measured");
    check(fake::log_wait("MEASURE pictures on the display, top: ", 0) != nullptr &&
              fake::log_wait("MEASURE pictures on the display, bottom: ", 0) != nullptr &&
              fake::log_wait("MEASURE causes: ", 0) != nullptr &&
              fake::log_wait("MEASURE loads: ", 0) != nullptr &&
              fake::log_wait("MEASURE overlaps: ", 0) != nullptr,
          "no MEASURE pictures on the display, causes, loads or overlaps lines for the part measured");
    const char* d = fake::log_wait("MEASURE pictures on the display, top: ", 0);
    unsigned long long on = 0;
    check(d != nullptr && strstr(d, "against the guest's VBlanks: on time ") != nullptr &&
              sscanf(strstr(d, "against the guest's VBlanks: on time "),
                     "against the guest's VBlanks: on time %llu", &on) == 1 && on >= 30,
          "the part measured has not its pictures on time");
    int windows = 0;
    for (int i = 0; fake::log_line(i) != nullptr; ++i)
      if (strncmp(fake::log_line(i), "WINDOW ", 7) == 0) ++windows;
    check(windows >= 3, "not a WINDOW line for each second and the last part");
  } else if (strcmp(g_case, "present-queue-no-timing") == 0 ||
             strcmp(g_case, "present-queue-interval0") == 0) {
// No compositor timing on the surfaces, or swap interval 0: nothing is
// queued, and every frame is still read and shown.
    const bool interval0 = strcmp(g_case, "present-queue-interval0") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(interval0 ? 1 : 4);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 60;
    a.skip = 4;
    a.interval = interval0 ? 0 : 1;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok: frames read 60, published 60,", 37) == 0,
          "the run did not end ok with 60 frames read");
    check(fake::frame_shown(59), "the last frame was not shown");
    int64_t t[4];
    check(fake::presentation_times(t, 4) == 0, "a presentation time was given");
    if (interval0) {
      check(fake::log_lines("present: new pictures shown as soon as they are ready") == 1,
            "the run with swap interval 0 does not say it shows pictures as soon as ready");
    } else {
      check(fake::log_lines("present: new pictures queued two refreshes apart") == 1,
            "the run does not say it queues");
      check(fake::log_lines("display clock: the top screen's compositor timing not available") ==
                    1 &&
                fake::log_lines(
                    "display clock: the bottom screen's compositor timing not available") == 1,
            "a screen whose compositor timing query fails is not said to have none");
    }
  } else if (strcmp(g_case, "skip-low") == 0 || strcmp(g_case, "skip-high") == 0 ||
             strncmp(g_case, "skip-", 5) == 0) {
    Args a;
// One below and one above the numbers 0-4, and the removed rules 1-3.
    a.skip = strcmp(g_case, "skip-low") == 0 ? -1 : strcmp(g_case, "skip-high") == 0 ? 5 : atoi(g_case + 5);
    start(a);
    char want[64];
    snprintf(want, sizeof want, "FAIL skip %d: the rules are 0 and 4", a.skip);
    check(fake::log_wait(want, 5000) != nullptr, "no line refuses the skip extra by name");
    check(fake::log_wait("END FAIL: start-up: the skip extra is out of range", 5000) != nullptr,
          "the run did not end at its start");
    check(fake::log_lines("present: skip rule") == 0, "a rule was named for a refused value");
    check(fake::log_lines("guest started:") == 0, "a guest was started");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "window-config-pick") == 0) {
    const EGLint dev[3][4] = {{10, 10, 10, 2}, {8, 8, 8, 8}, {8, 8, 8, 0}};
    check(pick_window_config(dev, 3) == 2, "the RG DS's order: not the 8/8/8/0 config");
    check(pick_window_config(dev, 2) == 1, "without 8/8/8/0: not the 8/8/8/8 config");
    check(pick_window_config(dev, 1) == -1, "only 10/10/10/2: a config was picked");
    check(pick_window_config(dev, 0) == -1, "no config: a config was picked");
    const EGLint mixed[4][4] = {{8, 8, 8, 8}, {5, 6, 5, 0}, {8, 8, 8, 0}, {8, 8, 8, 0}};
    check(pick_window_config(mixed, 4) == 2, "8/8/8/0 after 8/8/8/8: not the first 8/8/8/0");
    const EGLint near[3][4] = {{8, 8, 10, 0}, {8, 10, 8, 8}, {10, 8, 8, 0}};
    check(pick_window_config(near, 3) == -1, "a config with one 10-bit channel was picked");
    const EGLint odd[2][4] = {{8, 8, 8, 2}, {8, 8, 8, 8}};
    check(pick_window_config(odd, 2) == 1, "8/8/8/2 taken for 8/8/8/8");
    check(pick_window_config(dev + 2, 1) == 0, "an 8/8/8/0 config first: not picked");
  } else if (strcmp(g_case, "window-config-first") == 0) {
    fake::configs(3, 2); // only 8/8/8/0: the config picked is the list's first (index 0)
    start(Args());
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "8/8/8/0 first: the run did not end ok");
    check(fake::window_config() == 2, "8/8/8/0 first: the window surfaces have another config");
    check(fake::log_lines("egl: window config 0 of 1 matching") == 1,
          "8/8/8/0 first: the pick line does not name config 0");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "window-config-run") == 0 ||
             strcmp(g_case, "window-config-rgba") == 0 ||
             strcmp(g_case, "window-config-none") == 0) {
    const bool none = strcmp(g_case, "window-config-none") == 0;
    const bool rgba = strcmp(g_case, "window-config-rgba") == 0;
    fake::configs(none ? 1 : rgba ? 2 : 3);
    start(Args());
    const char* end = fake::log_wait("END ", 5000);
    if (none) {
      check(end != nullptr && strncmp(end, "END FAIL: start-up", 18) == 0,
            "no 8-bit config: the run did not end at its start");
      check(fake::log_lines("egl: window config -1 of 1 matching") == 1,
            "no 8-bit config: no line saying so");
      check(fake::window_config() == -1, "no 8-bit config: a window surface was made");
      check(fake::log_lines("guest started:") == 0, "no 8-bit config: a guest was started");
    } else {
      check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
      check(fake::window_config() == (rgba ? 1 : 2), "the window surfaces have another config");
      check(fake::log_lines(rgba ? "egl: window config 1 of 2 matching"
                                 : "egl: window config 2 of 3 matching") == 1,
            "the pick line does not name the config picked");
      check(fake::log_lines(rgba ? "egl: config R8 G8 B8 A8 native visual 1"
                                 : "egl: config R8 G8 B8 A0 native visual 2") == 1,
            "the config line does not name the config used");
    }
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "no-surfaceless") == 0) {
    fake::no_surfaceless(true);
    start(Args());
    check(fake::log_wait("FAIL EGL: configs 1, EGL_KHR_surfaceless_context no", 5000) != nullptr,
          "no line names the missing extension");
    check(fake::log_wait("END FAIL: start-up: no EGL context or surface", 5000) != nullptr,
          "the run did not end at its start");
    check(fake::log_lines("guest started:") == 0, "a guest was started");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "gles-lacking") == 0) {
    fake::gles_lacking(true);
    start(Args());
    check(fake::log_wait("FAIL OpenGL ES 3.1: an OpenGL ES 3.1 context without an extension the "
                         "renderer needs", 5000) != nullptr,
          "no line names what the context lacks");
    check(fake::log_wait("END FAIL: start-up: the GPU's OpenGL ES lacks what the renderer needs",
                         5000) != nullptr,
          "the run did not end at its start");
    check(fake::log_lines("guest started:") == 0, "a guest was started");
    stop();
    check_released("after stop()");
  } else if (strcmp(g_case, "slow") == 0) {
    Args a;
    a.image = "slow";
    a.frames = 20;
    a.quiet = 400;
    start(a);
    const char* end = fake::log_wait("END ", 10000);
    check(end != nullptr && strncmp(end, "END ok: frames read 20, published 20,", 37) == 0,
          "the run did not end ok with 20 frames read");
    const char* l = end != nullptr ? strstr(end, "the longest after it ") : nullptr;
    check(l != nullptr && atoi(l + 21) >= 140 && atoi(l + 21) < 400,
          "the longest wait is not one frame's 150 ms");
    check(reaped(guest_pid(0)), "the guest was not reaped");
  } else if (strcmp(g_case, "quiet") == 0) {
    Args a;
    a.image = "quiet";
    a.quiet = 300;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    start(a);
    check(fake::log_wait("FAIL the guest has published no frame for ", 5000) != nullptr,
          "no line names the quiet guest");
    const char* end = fake::log_wait("END ", 5000);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const double s = double(t1.tv_sec - t0.tv_sec) + double(t1.tv_nsec - t0.tv_nsec) / 1e9;
    check(end != nullptr && strncmp(end, "END FAIL: frames read 2, published 2,", 37) == 0,
          "the run did not end FAIL after the guest's 2 frames");
// SIGTERM first (exit 143), not the SIGKILL (137) at once.
    check(end != nullptr && strstr(end, "guest exit 143;") != nullptr,
          "the guest was not ended by SIGTERM");
    check(end != nullptr && strstr(end, "ended: the guest went quiet") != nullptr,
          "the END line does not say the guest went quiet");
    check(s < 3.0, "the run took 3 s or more to end");
    check(fake::log_lines("FAIL the guest did not end within 1000 ms of the stop request: ended by SIGTERM") == 1,
          "no line names the SIGTERM");
    check_end_log("fake guest: quiet, 5 frames\n", "ended: the guest went quiet", "quiet");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    check(fake::streams_open() == 0, "a stream is left open");
  } else if (strcmp(g_case, "quiet-stubborn") == 0) {
// a guest that ignores SIGTERM is killed after at most 500 ms more.
    Args a;
    a.image = "stubborn";
    a.quiet = 300;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    start(a);
    const char* end = fake::log_wait("END ", 6000);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const double s = double(t1.tv_sec - t0.tv_sec) + double(t1.tv_nsec - t0.tv_nsec) / 1e9;
    check(end != nullptr && strstr(end, "guest exit 137;") != nullptr,
          "the guest that ignores SIGTERM was not killed");
    check(fake::log_lines("FAIL the guest did not end within 1000 ms of the stop request: killed after SIGTERM did not end it") == 1,
          "no line names the kill after SIGTERM");
// 300 ms quiet + 1000 ms grace + 500 ms SIGTERM wait, and not much more than that.
    check(s >= 1.7 && s < 2.8, "the kill did not come 500 ms after the SIGTERM, and soon");
    check(reaped(guest_pid(0)), "the guest was not reaped");
    check(fake::streams_open() == 0, "a stream is left open");
  } else if (strcmp(g_case, "record") == 0 || strcmp(g_case, "record-prune") == 0 ||
             strcmp(g_case, "record-scripted") == 0) {
    // The recording files (app/jni/record.h). record: a run without an input script is
    // recorded into recordings/<start time>/: the save as it was before the run (a nested file
    // too), the guest's --record-input file (the fake guest writes it) and its log, which
    // <files>/guest.log links to. record-prune: of 6 older recordings the 2 oldest are deleted
    // (5 are left with the new one); a directory and a file whose names are not of the recording
    // form stay. record-scripted: a run with an input script records nothing, and its guest.log
    // is a file again, made anew where an earlier run's link (here dangling) was.
    char d[1400], f[1500];
    snprintf(d, sizeof d, "%s/save", g_files);
    mkdir(d, 0700);
    snprintf(d, sizeof d, "%s/save/savedata", g_files);
    mkdir(d, 0700);
    snprintf(f, sizeof f, "%s/save00.bin", d);
    put_file(f, "the save before");
    snprintf(f, sizeof f, "%s/save/top.bin", g_files);
    put_file(f, "top");
    snprintf(d, sizeof d, "%s/recordings", g_files);
    const bool prune = strcmp(g_case, "record-prune") == 0;
    const bool scripted = strcmp(g_case, "record-scripted") == 0;
    if (prune) {
      mkdir(d, 0700);
      for (int i = 1; i <= 6; ++i) {
        snprintf(f, sizeof f, "%s/20200101-00000%d", d, i);
        mkdir(f, 0700);
        snprintf(f, sizeof f, "%s/20200101-00000%d/play.input", d, i);
        put_file(f, "old");
      }
      snprintf(f, sizeof f, "%s/notes", d);
      mkdir(f, 0700);
      snprintf(f, sizeof f, "%s/20200101-000000-x", d);
      put_file(f, "not a recording's name");
    }
    char log[1400];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    if (scripted) check(symlink("recordings/gone/guest.log", log) == 0, "cannot plant the link");
    Args a;
    if (scripted) a.input = "walk.input";
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run did not end ok");
    const char* names = recordings();
    struct stat st;
    if (scripted) {
      check(names[0] == 0, "a scripted run made a recording");
      check(fake::log_lines("record: ") == 0, "a scripted run logged a recording");
      check(lstat(log, &st) == 0 && S_ISREG(st.st_mode), "guest.log is not a file");
      check(strstr(slurp(log), "fake guest: frames") != nullptr, "guest.log is not this run's");
      check(strstr(slurp(log), "fake guest: record") == nullptr, "the guest was given --record-input");
      const char* g = fake::log_wait("guest started:", 0);
      check(g != nullptr && strstr(g, ", record none") != nullptr, "the start line names a record");
    } else {
      // The new recording: the entry of 15 characters that is not one planted (2020...).
      char name[64] = "";
      for (const char* e = names; *e != 0;) {
        const char* bar = strchr(e, '|');
        if (bar - e == 15 && strncmp(e, "20200101", 8) != 0) snprintf(name, sizeof name, "%.15s", e);
        e = bar + 1;
      }
      char want[2048];
      if (prune) {
        snprintf(want, sizeof want, "20200101-000000-x|20200101-000003|20200101-000004|"
                 "20200101-000005|20200101-000006|%s|notes|", name);
        check(strcmp(names, want) == 0, "the oldest two were not the ones deleted");
        check(fake::log_wait("record: ", 0) != nullptr &&
                  strstr(fake::log_wait("record: ", 0), ", 2 older deleted") != nullptr,
              "the record line does not count 2 deleted");
      } else {
        snprintf(want, sizeof want, "%s|", name);
        check(strcmp(names, want) == 0, "not exactly one recording");
      }
      check(strlen(name) == 15 && name[8] == '-', "the recording is not named by its start time");
      snprintf(f, sizeof f, "%s/%s/save/savedata/save00.bin", d, name);
      check(strcmp(slurp(f), "the save before") == 0, "the nested save file was not copied");
      check(lstat(f, &st) == 0 && (st.st_mode & 0777) == 0600, "the copy is not 0600");
      snprintf(f, sizeof f, "%s/%s/save/top.bin", d, name);
      check(strcmp(slurp(f), "top") == 0, "the save's top file was not copied");
      snprintf(f, sizeof f, "%s/%s", d, name);
      check(lstat(f, &st) == 0 && (st.st_mode & 0777) == 0700, "the recording is not 0700");
      snprintf(f, sizeof f, "%s/%s/play.input", d, name);
      check(strcmp(slurp(f), "# fake guest record\n") == 0, "the guest's record is not there");
      snprintf(f, sizeof f, "%s/%s/guest.log", d, name);
      check(strstr(slurp(f), "fake guest: frames") != nullptr, "the recording has not the guest's log");
      char target[256] = "";
      const ssize_t tn = readlink(log, target, sizeof target - 1);
      target[tn > 0 ? tn : 0] = 0;
      snprintf(want, sizeof want, "recordings/%s/guest.log", name);
      check(strcmp(target, want) == 0, "guest.log does not link to the recording's log");
      const char* g = fake::log_wait("guest started:", 0);
      snprintf(want, sizeof want, ", record %s/%s/play.input", d, name);
      check(g != nullptr && strstr(g, want) != nullptr, "the start line does not name the record");
    }
  } else if (strcmp(g_case, "record-nolink") == 0) {
    // A recorded run where <files>/guest.log cannot become the symlink (as on a filesystem where
    // symlink() fails; here a non-empty directory stands in its way, so unlink and symlink both
    // fail): the run is recorded and ends ok, one line names the missing link, and the core still
    // reads the guest's log - its title line reaches logcat (title_step) from the recording's
    // guest.log.
    char d[1400], f[1500];
    snprintf(d, sizeof d, "%s/save", g_files);
    mkdir(d, 0700);
    char log[1400];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    check(mkdir(log, 0700) == 0, "cannot plant the directory");
    snprintf(f, sizeof f, "%s/keep", log);
    put_file(f, "in the way");
    Args a;
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run did not end ok");
    check(fake::log_lines("record: no link ") == 1, "the missing link is not named once");
    check(fake::log_lines("FAIL record") == 0, "the missing link is logged as a FAIL");
    check(fake::log_lines("guest: title Samus Returns EUR") == 1,
          "the guest's title line did not reach logcat without the link");
    const char* names = recordings();
    check(strlen(names) == 16, "not exactly one recording");
    snprintf(f, sizeof f, "%s/recordings/%.15s/guest.log", g_files, names);
    check(strstr(slurp(f), "fake guest: frames") != nullptr, "the recording has not the guest's log");
  } else if (strcmp(g_case, "measure-present") == 0) {
// The MEASURE present line (app.cpp PresentCount): a guest whose screens change every second
// frame, the bottom screen at every third of those changes (fake::bottom_change_every). Each
// present shows both screens; the top's never repeat its last picture, the bottom's do at
// two presents of three. Every part's mean is a number, and a frame is one present a screen.
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    fake::bottom_change_every(3);
    Args a;
    a.image = "paced";
    a.frames = 300;
    a.skip = 4;
    a.profile = 1;
    a.warmup = 1;
    a.measure = 2;
    start(a);
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    const char* m = fake::log_wait("MEASURE present: ", 0);
    unsigned long long frames = 0, n[2] = {}, same[2] = {};
    double v[2][8] = {}, rel[2] = {};
    check(m != nullptr &&
              sscanf(m, "MEASURE present: frames %llu; top presents %llu same %llu, ms a present "
                        "wall/cpu: dequeue %lf/%lf blit %lf/%lf swap %lf/%lf other %lf/%lf; bottom "
                        "presents %llu same %llu, ms a present wall/cpu: dequeue %lf/%lf blit "
                        "%lf/%lf swap %lf/%lf other %lf/%lf; release a frame wall/cpu %lf/%lf ms",
                     &frames, &n[0], &same[0], &v[0][0], &v[0][1], &v[0][2], &v[0][3], &v[0][4],
                     &v[0][5], &v[0][6], &v[0][7], &n[1], &same[1], &v[1][0], &v[1][1], &v[1][2],
                     &v[1][3], &v[1][4], &v[1][5], &v[1][6], &v[1][7], &rel[0], &rel[1]) == 23,
          "no MEASURE present line with every field");
    printf("%s: frames %llu, presents %llu / %llu, same %llu / %llu\n", g_case, frames, n[0], n[1],
           same[0], same[1]);
    check(frames >= 40 && n[0] == frames && n[1] == frames, "not one present a screen a frame");
    check(same[0] == 0, "a top present counted as its last picture again");
    check(same[1] * 3 + 3 >= n[1] * 2 && same[1] * 3 <= n[1] * 2 + 3,
          "not two of three bottom presents counted as its last picture again");
    bool sane = rel[0] >= 0 && rel[1] >= 0;
    for (int i = 0; i < 2; ++i)
      for (int k = 0; k < 8; ++k) sane = sane && v[i][k] >= 0 && v[i][k] < 1000;
    check(sane, "a part's mean is negative or absurd");
  } else if (strcmp(g_case, "counter") == 0 || strcmp(g_case, "counter-measure") == 0 ||
             strcmp(g_case, "counter-scripted") == 0) {
// counter: a guest paced at 60 Hz whose screens change on every
// second frame, the fake display with present times and queueing: hidden at the start (no
// digit drawn), R3 shows it - digits drawn (scissored clears) - and R3 hides it again, the
// hide's line naming 28-32 new pictures a second (30: every second refresh), and no digit is
// drawn after. counter-measure (--ei profile 1) and counter-scripted (--es input): R3 is
// refused by name and nothing is drawn.
    const bool on = strcmp(g_case, "counter") == 0;
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 300;
    a.skip = 4;
    if (strcmp(g_case, "counter-measure") == 0) a.profile = 1;
    if (strcmp(g_case, "counter-scripted") == 0) a.input = "walk.input";
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no frame shown");
    usleep(500000);
    check(fake::scissor_clears() == 0, "digits drawn before R3");
    counter_input();
    usleep(2500000);
    const int drawn = fake::scissor_clears();
    if (on) {
      check(fake::log_wait("counter: shown", 0) != nullptr, "R3 did not show the counter");
      check(drawn > 0, "no digit drawn while shown");
      counter_input();
      const char* h = fake::log_wait("counter: hidden; it showed ", 1000);
      int rate = -1;
      check(h != nullptr && sscanf(h, "counter: hidden; it showed %d", &rate) == 1, "no hide line");
      printf("counter: %d new pictures a second shown, %d scissored clears\n", rate, drawn);
      check(rate >= 28 && rate <= 32, "the counter did not show about 30 new pictures a second");
      usleep(300000);
      const int after = fake::scissor_clears();
      usleep(500000);
      check(fake::scissor_clears() == after, "digits drawn after R3 hid the counter");
    } else {
      check(fake::log_wait("counter: not in a measurement run", 0) != nullptr,
            "R3 was not refused by name in a measurement run");
      check(fake::log_lines("counter: shown") == 0 && drawn == 0, "the counter showed in a measurement run");
    }
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
  } else if (strcmp(g_case, "counter-forced") == 0) {
// --ei counter 1 shows the counter from the start in a
// measured run (--ei profile 1, a 2 s window), without R3; the same run without the extra
// draws nothing (counter-measure).
    fake::frame_timestamps(1);
    fake::present_queue(1);
    fake::screen_change_every(2);
    Args a;
    a.image = "paced";
    a.frames = 300;
    a.skip = 4;
    a.profile = 1;
    a.measure = 2;
    a.counter = 1;
    start(a);
    check(fake::log_wait("counter: shown from the start (--ei counter 1)", 5000) != nullptr,
          "the extra did not show the counter");
    const char* end = fake::log_wait("END ", 20000);
    check(end != nullptr && strncmp(end, "END ok", 6) == 0, "the run did not end ok");
    check(fake::scissor_clears() > 0, "no digit drawn with --ei counter 1");
    check(fake::log_wait("MEASURE pictures on the display, top: ", 0) != nullptr,
          "the measured run has no display line");
  } else if (strcmp(g_case, "counter-restart") == 0) {
// the counter shown in one run is hidden at the next run's start (am start after
// a run, onNewIntent: a second start in the same process).
    fake::frame_timestamps(1);
    fake::screen_change_every(2);
    for (int run = 0; run < 2; ++run) {
      Args a;
      a.image = "paced";
      a.frames = 200;
      const int from = fake::log_count();
      start(a);
      check(fake::log_wait("first frame shown", 5000, from) != nullptr, "no first frame");
      if (run == 0) {
        counter_input();
        usleep(2000000);
        check(fake::scissor_clears() > 0, "the first run drew no digit");
      } else {
        const int before = fake::scissor_clears();
        usleep(2000000);
        check(fake::scissor_clears() == before, "the second run drew digits without R3");
      }
      check(fake::log_wait("END ", 10000, from) != nullptr, "the run did not end");
      for (int i = 0; i < 100 && running(); ++i) usleep(10000);
      stop();
    }
  } else if (strcmp(g_case, "mark") == 0) {
// L3 (Input.java's mark) before the run marks nothing; during the run each press
// is one more in the boundary's app_mark (0x1c0), logged with its count.
    mark_input();
    check(fake::log_wait("input: mark: no run to mark", 0) != nullptr, "a mark before the run");
    fake::frame_ms(50);
    Args a;
    a.frames = 40;
    start(a);
    check(fake::log_wait("guest started:", 5000) != nullptr, "no guest");
    usleep(300000);
    mark_input();
    mark_input();
    check(fake::log_wait("input: mark 1 written for the guest", 0) != nullptr &&
              fake::log_wait("input: mark 2 written for the guest", 0) != nullptr,
          "the marks were not logged with their counts");
    char path[1300];
    snprintf(path, sizeof path, "%s/boundary.bin", g_files);
    uint32_t v = 0;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    check(fd >= 0 && pread(fd, &v, sizeof v, 0x1c0) == ssize_t(sizeof v) && v == 2,
          "app_mark is not 2");
    if (fd >= 0) close(fd);
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run did not end ok");
  } else if (strcmp(g_case, "focus-lost") == 0) {
// A and DOWN held, the stick pushed and L3 held when the window loses the focus
// (Input.focusLost -> lost): the boundary's sample holds no button and a centred stick; back,
// R3 alone is the counter, not a save, and L3's late release is no mark. A second loss with
// nothing held says so.
    fake::frame_ms(50);
    Args a;
    a.frames = 40;
    start(a);
    check(fake::log_wait("guest started:", 5000) != nullptr, "no guest");
    usleep(300000);
    char path[1300];
    snprintf(path, sizeof path, "%s/boundary.bin", g_files);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    void* base = fd < 0 ? MAP_FAILED : mmap(nullptr, boundary::kFileBytes, PROT_READ, MAP_SHARED, fd, 0);
    check(base != MAP_FAILED, "the boundary file could not be mapped");
    if (base != MAP_FAILED) {
      const boundary::Control& ctl = *static_cast<const boundary::Control*>(base);
      auto sample_is = [&ctl](uint32_t pad, uint32_t cpad) {
        boundary::Input in;
        for (int i = 0; i < 2000; ++i) {
          if (boundary::read_input(ctl, &in) && in.pad == pad && in.cpad == cpad) return true;
          usleep(1000);
        }
        printf("sample: pad 0x%03x cpad 0x%08x, want 0x%03x 0x%08x\n", unsigned(in.pad),
               unsigned(in.cpad), unsigned(pad), unsigned(cpad));
        return false;
      };
      pad(0x081);
      stick(0.5f, 0.0f);
      thumb(0, true);
      check(sample_is(0x081, boundary::cpad_word(78, 0)), "A+DOWN and the stick are not in the sample");
      lost_input();
      check(sample_is(0, 0), "after the focus loss a button or the stick is still held");
      check(fake::log_wait("input: focus lost: the buttons and the stick released", 0) != nullptr,
            "no line for the focus loss");
      thumb(1, true);
      thumb(1, false);
      thumb(0, false);
      check(fake::log_wait("counter: ", 2000) != nullptr, "R3 alone after the loss is not the counter");
      check(fake::log_lines("input: L3+R3") == 0 && fake::log_lines("state: saved") == 0,
            "L3 held across the loss made R3 a save");
      check(fake::log_lines("input: mark") == 0, "L3's release after the loss marked");
      lost_input();
      check(fake::log_wait("input: focus lost: nothing held", 0) != nullptr,
            "a loss with nothing held is not named");
      munmap(base, boundary::kFileBytes);
    }
    if (fd >= 0) close(fd);
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run did not end ok");
  } else if (strcmp(g_case, "state-save") == 0) {
    // L3+R3 saves the moment into <files>/states/quick: the guest's part and the
    // renderer's (the app's session_save, asked over the boundary); one save for a held chord, no
    // mark and no counter for its clicks; the note for the player once; the run goes on to its end.
    Args a;
    a.image = "states";
    a.frames = 60;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(100000);
    chord();
    const char* saved = fake::log_wait("state: saved: ", 5000);
    char want[1400];
    snprintf(want, sizeof want, "state: saved: %s/states/quick at frame ", g_files);
    check(saved != nullptr && strncmp(saved, want, strlen(want)) == 0, "no \"saved\" line naming states/quick");
    const unsigned at = saved != nullptr ? unsigned(atoi(saved + strlen(want))) : 0;
    char f[1400];
    snprintf(f, sizeof f, "%s/states/quick/renderer.bin", g_files);
    char text[64];
    snprintf(text, sizeof text, "fake renderer %u\n", at);
    check(strcmp(slurp(f), text) == 0, "renderer.bin is not the session's at the state's frame");
    snprintf(f, sizeof f, "%s/states/quick/fake.txt", g_files);
    snprintf(text, sizeof text, "fake state %u\n", at);
    check(strcmp(slurp(f), text) == 0, "the guest's part is not of the frame the line names");
    const char* n = note();
    check(n != nullptr && strncmp(n, "saved: ", 7) == 0, "the player gets no note");
    check(note() == nullptr, "the note came twice");
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run did not end ok");
    check(fake::log_lines("state: saved: ") == 1 && fake::renderer_saves() == 1, "a held chord saved more than once");
    check(fake::log_lines("input: mark") == 0 && fake::log_lines("counter:") == 0,
          "a chord's clicks marked or toggled the counter");
    check(fake::log_lines("guest started:") == 1, "a save started another guest");
  } else if (strcmp(g_case, "state-load") == 0) {
    // SELECT+L3+R3 loads the last state: this guest ends (exit 7), and a new guest
    // (--state-load, --state-saves live, the same --save-dir: the player's saves stay), boundary
    // and session start from it; SELECT is kept from the game while the chord holds it; the run
    // from the state is not recorded; the UI thread's input reaches the new boundary.
    Args a;
    a.image = "states";
    a.frames = 60;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(100000);
    chord();
    const char* saved = fake::log_wait("state: saved: ", 5000);
    char want[1400];
    snprintf(want, sizeof want, "state: saved: %s/states/quick at frame ", g_files);
    const unsigned at = saved != nullptr ? unsigned(atoi(saved + strlen(want))) : 0;
    usleep(200000);  // later frames, so that the load goes back
    int from = fake::log_count();
    pad(4);  // SELECT held first
    check(fake::log_wait("input: pad 0x004", 0, from) != nullptr, "SELECT did not reach the game");
    thumb(0, true);
    thumb(1, true);
    check(fake::log_wait("input: pad 0x000", 0, from) != nullptr, "SELECT was not taken from the game by the chord");
    thumb(1, false);
    thumb(0, false);
    pad(0);
    const char* loading = fake::log_wait("state: loading ", 5000, from);
    check(loading != nullptr, "no load");
    const char* first_end = fake::log_wait("END ", 0, from);
    check(first_end != nullptr && strncmp(first_end, "END ok:", 7) == 0 &&
              strstr(first_end, "guest exit 7") != nullptr &&
              strstr(first_end, "ended: the player loaded the state ") != nullptr,
          "the saving guest did not end ok with exit 7 for the load");
    int at_line = 0;
    const char* second = fake::log_wait("guest started:", 5000, from, &at_line);
    char st[1400];
    snprintf(st, sizeof st, "state %s/states/quick", g_files);
    check(second != nullptr && strstr(second, st) != nullptr, "no guest started from the state");
    check(fake::log_wait("record: none, a run from a state is not recorded", 0, from) != nullptr,
          "the run from the state was recorded");
    check(fake::log_wait("first frame shown", 5000, at_line) != nullptr, "the loaded run showed no frame");
    from = fake::log_count();
    thumb(0, true);
    thumb(0, false);
    check(fake::log_wait("input: mark 1 written for the guest", 2000, from) != nullptr,
          "L3 after the load did not reach the new boundary");
    const char* end = fake::log_wait("END ", 8000, at_line);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the loaded run did not end ok");
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    const char* g = slurp(log);
    char line[1500];
    snprintf(line, sizeof line, "guest: STATE loaded from %s/states/quick: frame %u, fake", g_files, at);
    check(strstr(g, line) != nullptr, "the new guest did not start at the state's frame");
    check(strstr(g, "fake guest: state-saves live\n") != nullptr, "the guest was not told --state-saves live");
    snprintf(line, sizeof line, "fake guest: save-dir %s/save\n", g_files);
    check(strstr(g, line) != nullptr, "the guest did not load with the run's own --save-dir");
    check(fake::sessions_live() == 0 || running(), "a session is left");
  } else if (strcmp(g_case, "state-refused") == 0) {
    // A refusal never ends the run - the guest's (its STATE line's reason), the
    // renderer's (the app's own reason), and a load of no state; each a note for the player.
    Args a;
    a.image = "states-refuse";
    a.frames = 80;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    usleep(100000);
    chord();
    const char* r1 = fake::log_wait("state: save refused: ", 5000);
    check(r1 != nullptr && strstr(r1, "STATE refused at frame") == nullptr &&
              strstr(r1, ": --measure (fake): in use, not stored yet") != nullptr,
          "the guest's refusal was not given with its reason");
    const char* n = note();
    check(n != nullptr && strncmp(n, "save refused: ", 14) == 0, "no note for the refusal");
    pad(4);
    chord();
    pad(0);
    const char* r2 = fake::log_wait("state: load refused: ", 5000);
    char want[1400];
    snprintf(want, sizeof want, "state: load refused: refused at frame");
    check(r2 != nullptr && strstr(r2, "/states/quick: its guest.bin is missing") != nullptr,
          "a load of no state was not refused with the guest's reason");
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "a refusal ended the run");
    check(fake::log_lines("guest started:") == 1, "a refusal started another guest");
  } else if (strcmp(g_case, "state-renderer") == 0) {
    // The renderer's part not written (GL holds what memory does not): the guest
    // refuses that save, the note gives the renderer's own reason, and no state is left.
    fake::renderer_save_fails(true);
    Args a;
    a.image = "states";
    a.frames = 60;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    chord();
    const char* r = fake::log_wait("state: save refused: ", 5000);
    check(r != nullptr && strstr(r, "the renderer's part: renderer state: a buffer was drawn into") != nullptr,
          "the renderer's refusal was not given with its reason");
    char d[1300];
    snprintf(d, sizeof d, "%s/states/quick", g_files);
    struct stat st;
    check(stat(d, &st) != 0, "a refused save left a state");
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "a refusal ended the run");
  } else if (strcmp(g_case, "state-start") == 0) {
    // --es state <name> starts the run from <files>/states/<name>: the session from its
    // renderer.bin, the boundary's first frame and the guest's --state-load from it, the player's
    // saves kept (--state-saves live), no recording.
    put_state("village", 7);
    Args a;
    a.image = "states";
    a.frames = 20;
    a.state = "village";
    start(a);
    const char* started = fake::log_wait("guest started:", 5000);
    char want[1400];
    snprintf(want, sizeof want, "state %s/states/village", g_files);
    check(started != nullptr && strstr(started, want) != nullptr, "the guest was not started from the state");
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END ok: frames read 20, published 20", 36) == 0,
          "the run from frame 7 did not read frames 7-19 and end ok");
    check(fake::frames_replayed() == 13, "not 13 frames replayed from frame 7");
    check(fake::log_lines("record: none, a run from a state is not recorded") == 1 &&
              strcmp(recordings(), "") == 0,
          "the run from a state was recorded");
    char log[1300];
    snprintf(log, sizeof log, "%s/guest.log", g_files);
    check(strstr(slurp(log), "fake guest: state-saves live\n") != nullptr, "not --state-saves live");
  } else if (strcmp(g_case, "state-start-bad") == 0) {
    // --es state naming no state ends the start by name (a note for the player); a
    // name that is not a plain file name is refused as every extra is.
    Args a;
    a.image = "states";
    a.state = "nothing";
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strstr(end, "END FAIL") != nullptr &&
              strstr(end, "start-up: the state's renderer part could not be loaded") != nullptr,
          "a missing state did not end the start by name");
    check(fake::log_lines("guest started:") == 0, "a guest was started without its state");
    const char* n = note();
    check(n != nullptr && strstr(n, "not a renderer state") != nullptr, "no note says why");
    for (int i = 0; i < 100 && running(); ++i) usleep(10000);
    stop();
    a.state = "../save";
    start(a);
    const char* bad = fake::log_wait("END FAIL: start-up: an extra names no plain file", 5000);
    check(bad != nullptr, "a state name with a path was not refused");
    for (int i = 0; i < 100 && running(); ++i) usleep(10000);
    stop();
  } else if (strcmp(g_case, "state-load-busy") == 0) {
    // A save and a second load asked while the guest has not answered a load
    // yet (the guest takes 1.5 s, publishing nothing) are both refused by name; the first load
    // still restarts exactly once, and the refused save did not replace the state.
    Args a;
    a.image = "states-slow";
    a.frames = 200;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    chord();
    const char* saved = fake::log_wait("state: saved: ", 5000);
    char want[1400];
    snprintf(want, sizeof want, "state: saved: %s/states/quick at frame ", g_files);
    check(saved != nullptr && strncmp(saved, want, strlen(want)) == 0, "no first save");
    const unsigned at = saved != nullptr ? unsigned(atoi(saved + strlen(want))) : 0;
    int from = fake::log_count();
    pad(4);
    chord();
    pad(0);
    check(fake::log_wait("state: load of ", 3000, from) != nullptr, "the load was not asked");
    from = fake::log_count();
    chord();  // a save during the load
    check(fake::log_wait("state: save refused: the last request is not answered yet", 1000, from) != nullptr,
          "a save during an open load was not refused by name");
    from = fake::log_count();
    pad(4);
    chord();  // a second load
    pad(0);
    check(fake::log_wait("state: load refused: the last request is not answered yet", 1000, from) != nullptr,
          "a second load during an open load was not refused by name");
    check(fake::log_wait("state: loading ", 5000) != nullptr, "the first load did not restart the run");
    const char* end2 = nullptr;
    int at1 = 0, at2 = 0;
    check(fake::log_wait("END ", 0, 0, &at1) != nullptr &&
              (end2 = fake::log_wait("END ", 8000, at1 + 1, &at2)) != nullptr && strncmp(end2, "END ok:", 7) == 0,
          "the run from the state did not end ok");
    check(fake::log_lines("guest started:") == 2 && fake::log_lines("state: loading ") == 1,
          "not exactly one restart for the load");
    char f[1400], text[64];
    snprintf(f, sizeof f, "%s/states/quick/fake.txt", g_files);
    snprintf(text, sizeof text, "fake state %u\n", at);
    check(strcmp(slurp(f), text) == 0, "the refused save replaced the state");
  } else if (strcmp(g_case, "state-load-input") == 0) {
    // The UI thread goes on writing input while a load replaces the boundary
    // (the old one unmapped, the new one made): no write into the unmapped page, the run from the
    // state ends ok.
    Args a;
    a.image = "states";
    a.frames = 60;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    chord();
    check(fake::log_wait("state: saved: ", 5000) != nullptr, "no save");
    const int from = fake::log_count();
    // The load's chord pressed and released at once (chord() holds it 100 ms, by when the load
    // has already restarted the run), so that the writes below span the restart.
    pad(4);
    thumb(0, true);
    thumb(1, true);
    thumb(1, false);
    thumb(0, false);
    pad(0);
    // From here only the spinning thread calls into input.cpp (the UI thread's role).
    static std::atomic<bool> spin{true};
    pthread_t t;
    pthread_create(&t, nullptr, [](void*) -> void* {
      for (int i = 0; spin.load(); ++i)
        stick(i & 1 ? 0.5f : 0.7f, 0.5f);
      return nullptr;
    }, nullptr);
    int at_line = 0;
    int at_loading = 0, at_stick = 0;
    check(fake::log_wait("state: loading ", 5000, from, &at_loading) != nullptr, "no load");
    check(fake::log_wait("input: stick ", 0, from, &at_stick) != nullptr && at_stick < at_loading,
          "the input writes did not begin before the restart");
    check(fake::log_wait("guest started:", 5000, from, &at_line) != nullptr &&
              fake::log_wait("first frame shown", 5000, at_line) != nullptr,
          "the run from the state showed no frame");
    usleep(100000);
    spin.store(false);
    pthread_join(t, nullptr);
    const char* end = fake::log_wait("END ", 8000, at_line);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run from the state did not end ok");
  } else if (strcmp(g_case, "state-stale-chord") == 0) {
    // A chord after a run's end (the activity still shows its last frame) is
    // not taken by the next run: that run neither saves over states/quick nor loads it.
    Args a;
    a.image = "states";
    a.frames = 5;
    start(a);
    check(fake::log_wait("END ", 5000) != nullptr, "the first run did not end");
    for (int i = 0; i < 100 && running(); ++i) usleep(10000);
    chord();  // L3+R3 after the end
    stop();
    const int from = fake::log_count();
    a.frames = 30;
    start(a);
    const char* end = fake::log_wait("END ", 8000, from);
    check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the second run did not end ok");
    check(fake::log_wait("state: save of ", 0, from) == nullptr && fake::log_wait("state: saved", 0, from) == nullptr,
          "a chord of the earlier run saved in the next run");
    char d[1300];
    snprintf(d, sizeof d, "%s/states/quick", g_files);
    struct stat st;
    check(stat(d, &st) != 0, "a state was written though no chord was pressed in this run");
  } else if (strcmp(g_case, "state-load-exit3") == 0) {
    // A guest that took the load (kStateLoading) but ended by another code
    // than 7 starts no run from the state.
    Args a;
    a.image = "states-load-exit3";
    a.frames = 60;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    chord();
    check(fake::log_wait("state: saved: ", 5000) != nullptr, "no save");
    pad(4);
    chord();
    pad(0);
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strstr(end, "guest exit 3") != nullptr, "the guest's exit 3 is not on the END line");
    for (int i = 0; i < 100 && running(); ++i) usleep(10000);
    check(!running(), "the run goes on");
    check(fake::log_lines("guest started:") == 1 && fake::log_lines("state: loading ") == 0,
          "a run was started from the state after a guest that did not end with 7");
  } else if (strcmp(g_case, "state-load-bad-renderer") == 0) {
    // The guest takes a load whose renderer.bin the session cannot read (it
    // checks only that the file is there): the run from the state ends at its start by name, with
    // a note for the player; no guest is started for it.
    Args a;
    a.image = "states";
    a.frames = 60;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    chord();
    check(fake::log_wait("state: saved: ", 5000) != nullptr, "no save");
    note();
    char f[1400];
    snprintf(f, sizeof f, "%s/states/quick/renderer.bin", g_files);
    put_file(f, "not a renderer state at all\n");
    const int from = fake::log_count();
    pad(4);
    chord();
    pad(0);
    int at1 = 0;
    check(fake::log_wait("END ", 5000, from, &at1) != nullptr, "the first run did not end");
    const char* end = fake::log_wait("END ", 5000, at1 + 1);
    check(end != nullptr && strstr(end, "END FAIL") != nullptr &&
              strstr(end, "start-up: the state's renderer part could not be loaded") != nullptr,
          "an unreadable renderer.bin did not end the run from the state by name");
    check(fake::log_lines("guest started:") == 1, "a guest was started without the renderer's part");
    const char* n = note();
    check(n != nullptr && strncmp(n, "load refused: ", 14) == 0 && strstr(n, "/states/quick") != nullptr,
          "no note names the refused load");
    for (int i = 0; i < 100 && running(); ++i) usleep(10000);
    check(!running(), "the run did not end");
  } else if (strcmp(g_case, "state-load-after-stop") == 0) {
    // After a renderer's stop the screens stay frozen; the ended run waits for the load chord:
    // running() is false and ended() names the stop with the hint; a save chord is refused by
    // note; the load starts a guest from the state and the run goes on again (running() true,
    // ended() null).
    fake::stop_at_frame(60);
    Args a;
    a.image = "states";
    a.frames = 2000;
    start(a);
    check(fake::log_wait("first frame shown", 5000) != nullptr, "no first frame");
    chord();
    const char* saved = fake::log_wait("state: saved: ", 5000);
    char want[1400];
    snprintf(want, sizeof want, "state: saved: %s/states/quick at frame ", g_files);
    const unsigned at = saved != nullptr ? unsigned(atoi(saved + strlen(want))) : 999;
    check(at < 60, "the save came after the stop's frame");
    const char* end = fake::log_wait("END ", 8000);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0, "the run did not end at the stop");
    for (int i = 0; i < 200 && running(); ++i) usleep(10000);
    check(!running(), "running() is true after the stop");
    const char* why = ended();
    check(why != nullptr && strstr(why, "The game stopped") == why &&
              strstr(why, "SELECT+L3+R3 loads the last state") != nullptr,
          "ended() does not name the stop with the load's hint");
    fake::stop_at_frame(-1);
    note();
    chord();  // L3+R3: a save, with no game left
    const char* n = nullptr;
    for (int i = 0; i < 200 && (n = note()) == nullptr; ++i) usleep(10000);
    check(n != nullptr && strncmp(n, "save refused: the run has ended", 31) == 0,
          "a save after the end was not refused by note");
    const int from = fake::log_count();
    pad(4);
    chord();
    pad(0);
    check(fake::log_wait("state: loading ", 5000, from) != nullptr, "the load chord after the stop started no run");
    int at_line = 0;
    const char* second = fake::log_wait("guest started:", 5000, from, &at_line);
    char st[1400];
    snprintf(st, sizeof st, "state %s/states/quick", g_files);
    check(second != nullptr && strstr(second, st) != nullptr, "no guest started from the state");
    check(fake::log_wait("first frame shown", 5000, at_line) != nullptr, "the loaded run showed no frame");
    check(running(), "running() is false in the run from the state");
    check(ended() == nullptr, "ended() still gives the old line in the run from the state");
    stop();
  } else if (strcmp(g_case, "state-load-after-end-none") == 0) {
    // The same wait with no state saved: the load is refused by note and the run stays ended
    // until the activity ends it (stop() returns). A measured run does not wait at all.
    Args a;
    a.image = "states";
    a.frames = 5;
    start(a);
    check(fake::log_wait("END ", 5000) != nullptr, "the run did not end");
    check(fake::log_wait("state: the run has ended; SELECT+L3+R3 loads ", 2000) != nullptr,
          "the player's run does not wait for a load");
    for (int i = 0; i < 200 && running(); ++i) usleep(10000);
    note();
    pad(4);
    chord();
    pad(0);
    const char* n = nullptr;
    for (int i = 0; i < 200 && (n = note()) == nullptr; ++i) usleep(10000);
    check(n != nullptr && strncmp(n, "load refused: no state saved in ", 32) == 0,
          "a load with no state was not refused by note");
    check(!running() && fake::log_lines("guest started:") == 1, "a run was started with no state");
    stop();
    const int from = fake::log_count();
    a.measure = 1;
    a.frames = 5;
    start(a);
    check(fake::log_wait("END ", 5000, from) != nullptr, "the measured run did not end");
    usleep(200000);
    check(fake::log_wait("state: the run has ended", 0, from) == nullptr, "a measured run waits for a load");
  } else if (strncmp(g_case, "save-", 5) == 0 || strncmp(g_case, "shader-", 7) == 0) {
// The save and shader-cache directories are the app's own and 0700.
    const bool save = g_case[0] == 's' && g_case[1] == 'a';
    const bool symlinked = strstr(g_case, "symlink") != nullptr;
    char d[1300], target[1300];
    snprintf(d, sizeof d, "%s/%s", g_files, save ? "save" : "shader-cache");
    snprintf(target, sizeof target, "%s/elsewhere", g_files);
    if (symlinked) {
      mkdir(target, 0755);
      chmod(target, 0755);
      check(symlink(target, d) == 0, "cannot make the symlink");
    } else {
      mkdir(d, 0777);
      chmod(d, 0777);
    }
    char want[1400];
    snprintf(want, sizeof want, "repaired %s: was mode 777, now 700", d);
    start(Args());
    const char* end = fake::log_wait("END ", 5000);
    struct stat st;
    if (save && symlinked) {
      check(fake::sensor_wait_enabled(ASENSOR_TYPE_GYROSCOPE, true, 2000),
            "the run's sensor thread did not turn the gyroscope on");
      check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 &&
                strstr(end, "start-up: the save directory is not the app's own") != nullptr,
            "a symlinked save directory did not stop the start with a named error");
      check(fake::log_lines("FAIL save directory ") == 1, "no line names the refused save directory");
      check(fake::log_lines("guest started:") == 0, "a guest was started on a refused save directory");
    } else {
      check(end != nullptr && strncmp(end, "END ok:", 7) == 0, "the run did not end ok");
      if (save) {
        check(fake::log_lines("repaired ") == 1, "not exactly one repair line");
        check(fake::log_wait(want, 0) != nullptr, "the repair line is missing");
      } else if (symlinked) {
        check(fake::log_wait("shader cache: off (", 0) != nullptr && fake::log_lines("repaired ") == 0,
              "a symlinked shader cache was not refused (cache off) by name");
      } else {
        check(fake::log_lines("repaired ") == 1, "not exactly one repair line");
        check(fake::log_wait(want, 0) != nullptr, "the repair line is missing");
      }
    }
    if (!symlinked) {
      check(lstat(d, &st) == 0 && (st.st_mode & 07777) == 0700, "the directory is not 0700 after the run");
    } else if (stat(target, &st) == 0) {
      check((st.st_mode & 07777) == 0755, "the symlink's target was changed");
    }
  } else if (strncmp(g_case, "session-", 8) == 0 || strncmp(g_case, "spawn-", 6) == 0 ||
             strcmp(g_case, "boundary-fails") == 0) {
    Args a;
    if (strcmp(g_case, "session-fails") == 0) fake::session_fails(true);
    if (strcmp(g_case, "session-fault") == 0) a.fault = "session";
    if (strcmp(g_case, "spawn-fault") == 0) a.fault = "spawn";
    char bdir[1300];
    snprintf(bdir, sizeof bdir, "%s/boundary.bin", g_files);
    if (strcmp(g_case, "boundary-fails") == 0) mkdir(bdir, 0700);
    start(a);
    const char* end = fake::log_wait("END ", 5000);
    check(end != nullptr && strncmp(end, "END FAIL", 8) == 0 && strstr(end, "start-up: ") != nullptr,
          "the run did not end with a named start-up failure");
    const bool spawned = strncmp(g_case, "spawn-", 6) == 0;
    check(fake::log_lines("guest started:") == (spawned ? 1 : 0),
          "a guest was started where none should be, or none was tried");
    check(guest_pid(0) == -1 || reaped(guest_pid(0)), "a guest is left");
    check(fake::streams_opened() == 1, "no stream was opened");
    check(fake::streams_open() == 0, "a stream is left open");
// A start-up failure inside the run leaves its end log too
// (written after the END line: waited for).
    fake::log_wait("end log: ", 5000);
    check_end_log("", "start-up: ", g_case);
  } else {
    printf("FAIL %s: no such case\n", g_case);
    return 2;
  }
// Every case ends with its last run released, as the activity's end would (a run already
// released only logs so), so none of its lines can follow the PASS line that run.sh checks
// last.
  stop();
  check(fake::sensor_queues_live() == 0, "a sensor thread outlives its case");
  check(fake::calls_after_close() == 0, "a callback was asked of a closed stream");
  check(fake::egl_misuse() == 0, "EGL was misused (a surface on a released window, a swap or a "
                                 "makeCurrent on a destroyed surface, a current surface destroyed)");
// A failed case must not leave its guest behind on the host: one still running (our child,
// not yet waited for, so its pid cannot be another process's) is killed.
  for (int i = 0, at = 0; fake::log_wait("guest started:", 0, at, &i) != nullptr; at = i + 1) {
    const int pid = guest_pid(i);
    int status;
    if (pid > 0 && waitpid(pid, &status, WNOHANG) == 0) {
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      check(false, "a guest was still running at the end");
    }
  }
  if (failures != 0) return 1;
  printf("PASS %s\n", g_case);
  return 0;
}
