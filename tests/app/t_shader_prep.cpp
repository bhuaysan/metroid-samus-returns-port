// Host test of the first start's link of the program list (app/jni/shader_prep.h) with
// stand-in driver strings, lists and links. Prints "PASS shader_prep" last, or "FAIL ..." lines
// and exits 1. Argument: a scratch directory.
//   stamp     the text reads back as written; another versionCode, GL_RENDERER or GL_VERSION,
//             a cut or empty stamp, a programs line of 0, a renderer with a line break: not current
//   pool      1036 jobs on 4 threads each run exactly once, job 0 first, on all 4 threads; a
//             thread whose begin() fails takes none (the others do all); none starts: 0 ran;
//             a stop ends the threads before their next job; failed jobs counted; every begun
//             thread ended
//   first     no stamp: the list made, every job linked, the stamp written (phases check, list,
//             link, done); the same again: current, no list made, no job, the phase never past
//             check (no screen); versionCode, renderer or version changed: linked again and
//             stamped anew
//   partial   undecoded materials: every job linked, no stamp; a failed link: no stamp (and an
//             old stamp of another driver removed); no driver strings or no list: failed, no
//             job; stopped: no stamp; the stamp not writable: incomplete; a late stop for an
//             older prepare does not stop the next one, a stop for this or a newer one does
#include "shader_prep.h"

#include <sys/stat.h>
#include <time.h>

#include <atomic>

namespace {

int g_fail = 0;
#define CHECK(c)                                  \
  do {                                            \
    if (!(c)) {                                   \
      printf("FAIL line %d: %s\n", __LINE__, #c); \
      g_fail = 1;                                 \
    }                                             \
  } while (0)

using namespace shader_prep;

constexpr uint32_t kMaxJobs = 2000;

// A stand-in device: driver strings, a list of `jobs` with `undecoded` materials, links that
// count each job, fail where asked, and note the thread and the order.
struct Fake {
  const char* renderer = "Mali-G52";
  const char* version = "OpenGL ES 3.2 v1.r32p1";
  bool driver_ok = true, list_ok = true;
  uint32_t jobs = 1036, undecoded = 0;
  int lists = 0;                     // make_list calls
  std::atomic<int> runs[kMaxJobs];   // per job
  std::atomic<int> began{0}, ended{0}, per_worker[kThreads];
  std::atomic<uint32_t> order{0};
  uint32_t first_job = ~0u;          // the job that started first
  int fail_begin = -1;               // a worker whose begin() fails (-2: all)
  uint32_t fail_job = ~0u;           // a job whose link fails
  Stops* stop_at_half = nullptr;    // asks for stop_id as the half-way job starts
  int64_t stop_id = 0;
  int sleep_us = 0;
  int phase_ms = 0;  // driver() and make_list() take this long (so that a watcher sees them)
  // The phase each callback ran in, read from the Progress it was given: deterministic, where a
  // polling watcher can miss a short phase under load.
  Progress* p = nullptr;
  std::atomic<bool> ran_in[kDone + 1];
  void note() {
    if (p == nullptr) return;
    const uint32_t ph = p->phase.load();
    if (ph <= kDone) ran_in[ph].store(true);
  }
  Fake() {
    for (auto& b : ran_in) b.store(false);
    for (auto& r : runs) r.store(0);
    for (auto& w : per_worker) w.store(0);
  }
};

void nap_ms(int ms) {
  timespec t = {0, long(ms) * 1000000};
  nanosleep(&t, nullptr);
}

bool driver(void* ctx, char* r, size_t rs, char* v, size_t vs, char* err, size_t es) {
  Fake& f = *static_cast<Fake*>(ctx);
  f.note();
  nap_ms(f.phase_ms);
  if (!f.driver_ok) return snprintf(err, es, "no EGL context"), false;
  snprintf(r, rs, "%s", f.renderer);
  snprintf(v, vs, "%s", f.version);
  return true;
}
bool make_list(void* ctx, uint32_t* jobs, uint32_t* undecoded, char* err, size_t es) {
  Fake& f = *static_cast<Fake*>(ctx);
  ++f.lists;
  f.note();
  nap_ms(f.phase_ms);
  if (!f.list_ok) return snprintf(err, es, "no shader list in the RomFS"), false;
  *jobs = f.jobs, *undecoded = f.undecoded;
  return true;
}
bool begin(void* ctx, int w) {
  Fake& f = *static_cast<Fake*>(ctx);
  if (f.fail_begin == w || f.fail_begin == -2) return false;
  f.began.fetch_add(1);
  return true;
}
bool job(void* ctx, int w, uint32_t i) {
  Fake& f = *static_cast<Fake*>(ctx);
  if (f.order.fetch_add(1) == 0) f.first_job = i;
  f.note();
  if (i < kMaxJobs) f.runs[i].fetch_add(1);
  f.per_worker[w].fetch_add(1);
  // The stop comes as the half-way job starts: every thread then takes at most the one job it
  // was already reaching for.
  if (f.stop_at_half != nullptr && i == f.jobs / 2) f.stop_at_half->ask(f.stop_id);
  if (f.sleep_us > 0) {
    timespec t = {0, long(f.sleep_us) * 1000};
    nanosleep(&t, nullptr);
  }
  return i != f.fail_job;
}
void end(void* ctx, int) { static_cast<Fake*>(ctx)->ended.fetch_add(1); }

Io io_of(Fake& f) { return Io{&f, driver, make_list, Worker{&f, begin, job, end}}; }

bool exists(const char* path) {
  struct stat st;
  return stat(path, &st) == 0;
}

// Watches the phases prepare() goes through (a thread polling).
struct Watch {
  Progress* p;
  std::atomic<bool> quit{false};
  bool seen[kDone + 1] = {};
  pthread_t t;
  static void* run(void* a) {
    Watch& w = *static_cast<Watch*>(a);
    while (!w.quit.load()) {
      const uint32_t ph = w.p->phase.load();
      if (ph <= kDone) w.seen[ph] = true;
    }
    return nullptr;
  }
};

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return printf("usage: t_shader_prep <scratch dir>\n"), 2;
  char stamp[1100];
  snprintf(stamp, sizeof stamp, "%s/shader-prep.stamp", argv[1]);
  unlink(stamp);

  // --- stamp ---
  {
    char t[1200];
    CHECK(stamp_text(t, sizeof t, 3, "Mali-G52", "OpenGL ES 3.2 v1", 1036));
    CHECK(strcmp(t, "shader-list 2\nversionCode 3\nGL_RENDERER Mali-G52\n"
                    "GL_VERSION OpenGL ES 3.2 v1\nprograms 1036\n") == 0);
    CHECK(stamp_current(t, 3, "Mali-G52", "OpenGL ES 3.2 v1"));
    CHECK(!stamp_current(t, 4, "Mali-G52", "OpenGL ES 3.2 v1"));
    CHECK(!stamp_current(t, 3, "Mali-G57", "OpenGL ES 3.2 v1"));
    CHECK(!stamp_current(t, 3, "Mali-G52", "OpenGL ES 3.2 v2"));
    CHECK(!stamp_current(t, 3, "Mali-G5", "OpenGL ES 3.2 v1"));  // a prefix is not the string
    CHECK(!stamp_current(nullptr, 3, "Mali-G52", "OpenGL ES 3.2 v1"));
    CHECK(!stamp_current("", 3, "Mali-G52", "OpenGL ES 3.2 v1"));
    char cut[1200];
    snprintf(cut, sizeof cut, "%.*s", int(strlen(t) - 1), t);  // the last line break missing
    CHECK(!stamp_current(cut, 3, "Mali-G52", "OpenGL ES 3.2 v1"));
    CHECK(stamp_text(t, sizeof t, 3, "Mali-G52", "OpenGL ES 3.2 v1", 0));
    CHECK(!stamp_current(t, 3, "Mali-G52", "OpenGL ES 3.2 v1"));  // no programs: not a list
    CHECK(!stamp_text(t, sizeof t, 3, "Mali\nG52", "v1", 1));
    CHECK(!stamp_current("shader-list 2\nversionCode 3\n", 3, "Mali\nG52", "v1"));
    // A stamp from before the linked pairs were made at the first start is not current.
    CHECK(!stamp_current("shader-list 1\nversionCode 3\nGL_RENDERER Mali-G52\n"
                         "GL_VERSION OpenGL ES 3.2 v1\nprograms 1036\n", 3, "Mali-G52",
                         "OpenGL ES 3.2 v1"));
    CHECK(!stamp_text(t, 20, 3, "Mali-G52", "v1", 1));  // does not fit
    char buf[64];
    CHECK(stamp_read(stamp, buf, sizeof buf) == nullptr);
    CHECK(stamp_write(stamp, "abc\n") && strcmp(stamp_read(stamp, buf, sizeof buf), "abc\n") == 0);
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", stamp);
    CHECK(!exists(tmp));
    char nodir[1200];
    snprintf(nodir, sizeof nodir, "%s/no-such-dir/stamp", argv[1]);
    CHECK(!stamp_write(nodir, "abc\n") && !exists(nodir));
    unlink(stamp);
  }

  // --- pool ---
  {
    Fake f;
    f.sleep_us = 500;  // 1036 jobs take 0.5 s on one thread: every thread starts long before
    Progress p;
    const uint32_t ran = run_pool(kThreads, f.jobs, Worker{&f, begin, job, end}, &p, nullptr);
    CHECK(ran == f.jobs && p.total.load() == f.jobs && p.done.load() == f.jobs);
    bool once = true;
    for (uint32_t i = 0; i < f.jobs; ++i) once = once && f.runs[i].load() == 1;
    CHECK(once);
    CHECK(f.first_job == 0);
    for (int w = 0; w < kThreads; ++w) CHECK(f.per_worker[w].load() > 0);
    CHECK(f.began.load() == kThreads && f.ended.load() == kThreads);
    CHECK(p.failed.load() == 0);
  }
  {
    Fake f;  // worker 2 gets no context: the others do every job
    f.fail_begin = 2;
    f.fail_job = 7;
    Progress p;
    CHECK(run_pool(kThreads, f.jobs, Worker{&f, begin, job, end}, &p, nullptr) == f.jobs);
    CHECK(f.per_worker[2].load() == 0 && f.began.load() == 3 && f.ended.load() == 3);
    CHECK(p.failed.load() == 1);
  }
  {
    Fake f;  // no worker starts
    f.fail_begin = -2;
    Progress p;
    CHECK(run_pool(kThreads, f.jobs, Worker{&f, begin, job, end}, &p, nullptr) == 0);
    CHECK(f.ended.load() == 0);
  }
  {
    Fake f;  // a stop halfway: no thread takes another job
    Stops stops;
    f.stop_at_half = &stops, f.stop_id = 1;
    f.sleep_us = 100;
    Progress p;
    const Stop stop{&stops, 1};
    const uint32_t ran = run_pool(kThreads, f.jobs, Worker{&f, begin, job, end}, &p, &stop);
    CHECK(ran > f.jobs / 2 && ran <= f.jobs / 2 + kThreads);
    CHECK(f.ended.load() == kThreads);
  }

  // --- first ---
  {
    Fake f;
    Progress p;
    f.p = &p;
    Outcome o = prepare(stamp, 3, kThreads, io_of(f), &p, nullptr);
    CHECK(o.result == kComplete && o.jobs == 1036 && o.ran == 1036 && o.failed == 0);
    CHECK(f.lists == 1 && p.phase.load() == kDone && p.done.load() == 1036);
    // The driver ran in check, the list in list, every job in link; nothing in another phase.
    CHECK(f.ran_in[kCheck].load() && f.ran_in[kList].load() && f.ran_in[kLink].load());
    CHECK(!f.ran_in[kIdle].load() && !f.ran_in[kDone].load());
    char buf[1400], want[1200];
    stamp_text(want, sizeof want, 3, f.renderer, f.version, 1036);
    CHECK(stamp_read(stamp, buf, sizeof buf) && strcmp(buf, want) == 0);

    // The second start: current, nothing made, the phase never past check (no screen).
    Fake g;
    g.phase_ms = 50;
    Progress q;
    Watch v;
    v.p = &q;
    pthread_create(&v.t, nullptr, Watch::run, &v);
    o = prepare(stamp, 3, kThreads, io_of(g), &q, nullptr);
    v.quit.store(true);
    pthread_join(v.t, nullptr);
    CHECK(o.result == kCurrent && g.lists == 0 && g.order.load() == 0 && g.began.load() == 0);
    CHECK(!v.seen[kList] && !v.seen[kLink] && q.total.load() == 0);

    // A new versionCode, another renderer, another version: each links again and stamps anew.
    for (int k = 0; k < 3; ++k) {
      Fake h;
      if (k == 1) h.renderer = "Mali-G57";
      if (k == 2) h.renderer = "Mali-G57", h.version = "OpenGL ES 3.2 v1.r38p0";  // only it new
      const int64_t code = 4;
      Progress r;
      o = prepare(stamp, code, kThreads, io_of(h), &r, nullptr);
      CHECK(o.result == kComplete && h.lists == 1 && h.order.load() == 1036);
      stamp_text(want, sizeof want, code, h.renderer, h.version, 1036);
      CHECK(stamp_read(stamp, buf, sizeof buf) && strcmp(buf, want) == 0);
    }
    unlink(stamp);
  }

  // --- partial ---
  {
    char buf[1400];
    Fake f;  // a cut RomFS: 36 programs, 449 materials undecoded
    f.jobs = 36, f.undecoded = 449;
    Progress p;
    Outcome o = prepare(stamp, 3, kThreads, io_of(f), &p, nullptr);
    CHECK(o.result == kIncomplete && o.ran == 36 && f.order.load() == 36 && o.undecoded == 449);
    CHECK(!exists(stamp) && strstr(o.why, "449 materials undecoded") != nullptr);

    // An old stamp of another driver, then a failed link: the old stamp is gone, none written.
    char old[1200];
    stamp_text(old, sizeof old, 3, "Mali-G31", "v0", 1036);
    CHECK(stamp_write(stamp, old));
    Fake g;
    g.fail_job = 500;
    o = prepare(stamp, 3, kThreads, io_of(g), &p, nullptr);
    CHECK(o.result == kIncomplete && o.failed == 1 && o.ran == 1036 && !exists(stamp));

    Fake h;  // no driver strings: nothing made
    h.driver_ok = false;
    o = prepare(stamp, 3, kThreads, io_of(h), &p, nullptr);
    CHECK(o.result == kFailed && h.lists == 0 && h.order.load() == 0 && !exists(stamp));
    CHECK(strcmp(o.why, "no EGL context") == 0 && p.phase.load() == kDone);

    Fake i;  // no list
    i.list_ok = false;
    o = prepare(stamp, 3, kThreads, io_of(i), &p, nullptr);
    CHECK(o.result == kFailed && i.order.load() == 0 && !exists(stamp));

    Fake j;  // no worker gets a context
    j.fail_begin = -2;
    o = prepare(stamp, 3, kThreads, io_of(j), &p, nullptr);
    CHECK(o.result == kFailed && !exists(stamp));

    Fake k;  // stopped halfway (the activity ended)
    Stops stops;
    k.stop_at_half = &stops, k.stop_id = 7;
    k.sleep_us = 100;
    const Stop stop7{&stops, 7};
    o = prepare(stamp, 3, kThreads, io_of(k), &p, &stop7);
    CHECK(o.result == kStopped && o.ran < 1036 && !exists(stamp));

    // A stop arrives late, for prepare 7 (ended) and as late as can be, while prepare 8 links:
    // 8 links every job and is stamped. A stop for 8, before 8 starts, stops it before its list;
    // one for a later prepare stops 8 too.
    Fake m;
    m.stop_at_half = &stops, m.stop_id = 7;
    m.sleep_us = 100;
    const Stop stop8{&stops, 8};
    o = prepare(stamp, 3, kThreads, io_of(m), &p, &stop8);
    CHECK(o.result == kComplete && o.ran == 1036 && m.order.load() == 1036 && exists(stamp));
    CHECK(unlink(stamp) == 0);
    Fake n;
    stops.ask(8);
    o = prepare(stamp, 3, kThreads, io_of(n), &p, &stop8);
    CHECK(o.result == kStopped && n.lists == 0 && n.order.load() == 0 && !exists(stamp));
    Fake q;
    stops.ask(5);  // an older stop, late: the word stays at 8, prepare 8 stays stopped
    o = prepare(stamp, 3, kThreads, io_of(n), &p, &stop8);
    CHECK(o.result == kStopped && n.order.load() == 0 && !exists(stamp));
    const Stop stop9{&stops, 9};
    o = prepare(stamp, 3, kThreads, io_of(q), &p, &stop9);
    CHECK(o.result == kComplete && exists(stamp));
    CHECK(unlink(stamp) == 0);
    stops.ask(10);
    o = prepare(stamp, 3, kThreads, io_of(q), &p, &stop9);
    CHECK(o.result == kStopped && !exists(stamp));

    Fake l;  // the stamp cannot be written (its directory is missing)
    char nodir[1200];
    snprintf(nodir, sizeof nodir, "%s/no-such-dir/stamp", argv[1]);
    o = prepare(nodir, 3, kThreads, io_of(l), &p, nullptr);
    CHECK(o.result == kIncomplete && l.order.load() == 1036 && !exists(nodir));
    (void)buf;
  }
  if (g_fail) return 1;
  printf("PASS shader_prep\n");
  return 0;
}
