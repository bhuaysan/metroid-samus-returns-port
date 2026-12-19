// The program list linked before play: the rules of the stamp, the link pool and the order of the
// first start, without GL, EGL or JNI, so that tests/app's t_shader_prep runs them on the host
// with stand-in links. The platform gives them the device's driver, the list
// (runtime/pica/replay/shaderlist.h) and the links (fshader::prelink); the caller shows the
// progress.
//
// The first start (and a start after a new versionCode or another GL_RENDERER / GL_VERSION)
// makes the list from the RomFS and links every program of it into the shader cache on
// kThreads threads; then it writes the stamp, and only when the list was whole and every link
// went in: a list with an undecoded material (a cut RomFS) or a link that failed is never stamped
// complete, so the next start tries again. A start whose stamp matches makes no list and links
// nothing (the caller then shows no screen).
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <atomic>

namespace shader_prep {

// The pool runs on at most this many threads.
constexpr int kThreads = 4;

// --- the stops ---------------------------------------------------------------------------------
// The caller numbers its prepares (1, 2, ...) and asks to stop prepare `id` and every earlier one.
// The stops are one word, the highest id asked, only ever raised (a compare-and-swap to the
// larger); a prepare stops once that word reaches its own id. A stop therefore names the prepares
// it ends by their numbers: one that arrives late - after its prepare ended and the next began -
// ends nothing newer.
class Stops {
 public:
  void ask(int64_t id) {
    int64_t was = upto_.load();
    while (was < id && !upto_.compare_exchange_weak(was, id)) {
    }
  }
  bool asked(int64_t id) const { return id <= upto_.load(); }

 private:
  std::atomic<int64_t> upto_{0};
};

// One prepare's stop: `stops` asked for its `id` (or a later one). No stops: never.
struct Stop {
  const Stops* stops;
  int64_t id;
  bool now() const { return stops != nullptr && stops->asked(id); }
};

// --- the stamp ---------------------------------------------------------------------------------
// One text file in the shader cache, "shader-list 2" (1: before the first start linked the pairs;
// a stamp of that kind is not current, so the next start links them), and one line each for the
// versionCode, the driver's GL_RENDERER and GL_VERSION (the strings fshader.cpp's binary keys
// hold), and the number of programs linked. False when a string holds a line break (it could not
// be read back as written) or the text does not fit.
inline bool stamp_text(char* out, size_t size, int64_t version_code, const char* renderer,
                       const char* version, uint32_t programs) {
  if (strpbrk(renderer, "\r\n") != nullptr || strpbrk(version, "\r\n") != nullptr) return false;
  const int n = snprintf(out, size,
                         "shader-list 2\nversionCode %lld\nGL_RENDERER %s\nGL_VERSION %s\n"
                         "programs %u\n",
                         (long long)version_code, renderer, version, programs);
  return n > 0 && size_t(n) < size;
}

// Whether `stamp` (a stamp file's text, nullptr for none) was written for this versionCode and
// driver: its first four lines exactly as stamp_text writes them, then a programs line.
inline bool stamp_current(const char* stamp, int64_t version_code, const char* renderer,
                          const char* version) {
  if (stamp == nullptr) return false;
  char want[1200];
  if (!stamp_text(want, sizeof want, version_code, renderer, version, 0)) return false;
  const char* tail = strstr(want, "programs ");
  const size_t head = size_t(tail - want);
  if (strncmp(stamp, want, head) != 0) return false;
  unsigned n = 0;
  char end = 0;
  return sscanf(stamp + head, "programs %u%c", &n, &end) == 2 && end == '\n' && n > 0;
}

// The stamp file's text into `buf` (cut at size - 1), or nullptr when there is none.
inline const char* stamp_read(const char* path, char* buf, size_t size) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return nullptr;
  size_t n = 0;
  for (ssize_t k; n + 1 < size && (k = read(fd, buf + n, size - 1 - n)) > 0;) n += size_t(k);
  close(fd);
  buf[n] = '\0';
  return buf;
}

// Writes `text` as the stamp: <path>.tmp, synced, renamed over <path>; the directory synced, so
// that the rename itself survives a power loss. The binaries are not synced (fshader.cpp): a
// stamp may outlive a binary a power loss cut, and that program then links in play (logged).
// False (and no stamp) when any step fails.
inline bool stamp_write(const char* path, const char* text) {
  char tmp[1300];
  if (size_t(snprintf(tmp, sizeof tmp, "%s.tmp", path)) >= sizeof tmp) return false;
  const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  const size_t n = strlen(text);
  const bool ok = write(fd, text, n) == ssize_t(n) && fsync(fd) == 0;
  if (close(fd) != 0 || !ok || rename(tmp, path) != 0) {
    unlink(tmp);
    return false;
  }
  char dir[1300];
  snprintf(dir, sizeof dir, "%s", path);
  if (char* slash = strrchr(dir, '/')) {
    *slash = '\0';
    const int d = open(dir[0] != '\0' ? dir : "/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (d >= 0) fsync(d), close(d);
  }
  return true;
}

// --- the progress ------------------------------------------------------------------------------
enum Phase : uint32_t {
  kIdle,   // nothing asked yet
  kCheck,  // the driver's strings and the stamp: no screen
  kList,   // the list is made from the RomFS: the screen shows
  kLink,   // the programs are linked: done of total
  kDone,
};
struct Progress {
  std::atomic<uint32_t> phase{kIdle};
  std::atomic<uint32_t> done{0}, total{0};  // jobs finished (linked, cached or failed) of all
  std::atomic<uint32_t> failed{0};
  void reset() {
    phase.store(kIdle), done.store(0), total.store(0), failed.store(0);
  }
};

// --- the pool -----------------------------------------------------------------------------------
// One worker per thread: begin() sets the thread up (on the device its own GL context), job() does
// job `i` (false: it failed), end() tears the thread down; called only after a begin() that
// returned true.
struct Worker {
  void* ctx;
  bool (*begin)(void* ctx, int worker);
  bool (*job)(void* ctx, int worker, uint32_t i);
  void (*end)(void* ctx, int worker);
};

namespace detail {
struct Shared {
  const Worker* w;
  uint32_t n;
  std::atomic<uint32_t> next{0};
  Progress* p;
  const Stop* stop;
};
struct Slot {
  Shared* s;
  int worker;
  pthread_t thread;
  bool live;
};
inline void* pool_thread(void* arg) {
  Slot& t = *static_cast<Slot*>(arg);
  Shared& s = *t.s;
  if (!s.w->begin(s.w->ctx, t.worker)) return nullptr;
  for (;;) {
    if (s.stop != nullptr && s.stop->now()) break;
    const uint32_t i = s.next.fetch_add(1);
    if (i >= s.n) break;
    if (!s.w->job(s.w->ctx, t.worker, i)) s.p->failed.fetch_add(1);
    s.p->done.fetch_add(1);
  }
  s.w->end(s.w->ctx, t.worker);
  return nullptr;
}
}  // namespace detail

// Runs jobs 0 to n - 1 on `threads` threads (1 to kThreads): each thread takes the next index
// from one counter, so the jobs start in order (job 0 first: the vertex program) and each runs
// exactly once. A thread whose begin() fails takes no job; `stop`, when set, ends every thread
// before its next job. Sets p->total to n; p->done counts the jobs that ran. Returns once every
// thread has ended: the number of jobs that ran.
inline uint32_t run_pool(int threads, uint32_t n, const Worker& w, Progress* p,
                         const Stop* stop) {
  if (threads < 1) threads = 1;
  if (threads > kThreads) threads = kThreads;
  detail::Shared s;
  s.w = &w, s.n = n, s.p = p, s.stop = stop;
  p->total.store(n);
  detail::Slot slot[kThreads];
  for (int t = 0; t < threads; ++t) {
    slot[t] = {&s, t, {}, false};
    slot[t].live = pthread_create(&slot[t].thread, nullptr, detail::pool_thread, &slot[t]) == 0;
  }
  for (int t = 0; t < threads; ++t)
    if (slot[t].live) pthread_join(slot[t].thread, nullptr);
  return p->done.load();
}

// --- the first start ----------------------------------------------------------------------------
// What prepare() needs from the device. driver(): GL_RENDERER and GL_VERSION (on the device from a
// context made for it). make_list(): the list from the RomFS: its jobs (the vertex program and
// every fragment program) and its undecoded materials. Both false with a reason in `err`.
struct Io {
  void* ctx;
  bool (*driver)(void* ctx, char* renderer, size_t rsize, char* version, size_t vsize, char* err,
                 size_t esize);
  bool (*make_list)(void* ctx, uint32_t* jobs, uint32_t* undecoded, char* err, size_t esize);
  Worker worker;  // job i links the list's i-th program
};

enum Result : uint8_t {
  kCurrent,     // the stamp matches: nothing made, nothing linked
  kComplete,    // the whole list linked, the stamp written
  kIncomplete,  // linked what there was; no stamp (undecoded materials, failed links or the
                // stamp not written): the next start tries again
  kFailed,      // no driver strings, no list or no worker: nothing linked; no stamp
  kStopped,     // stopped (the activity ended); no stamp
};
inline const char* result_name(Result r) {
  switch (r) {
    case kCurrent: return "current";
    case kComplete: return "complete";
    case kIncomplete: return "incomplete";
    case kFailed: return "failed";
    case kStopped: return "stopped";
  }
  return "?";
}

struct Outcome {
  Result result;
  uint32_t jobs, ran, failed, undecoded;
  char why[256];  // what made it other than current or complete
  char renderer[256], version[256];
};

// The first start's order: the driver, the stamp (current: done), the old stamp removed, the
// list, the links on `threads` threads, the stamp when the list is whole and every job linked.
inline Outcome prepare(const char* stamp_path, int64_t version_code, int threads, const Io& io,
                       Progress* p, const Stop* stop) {
  Outcome o = {};
  p->reset();
  p->phase.store(kCheck);
  auto finish = [&](Result r) {
    o.result = r;
    p->phase.store(kDone);
    return o;
  };
  if (!io.driver(io.ctx, o.renderer, sizeof o.renderer, o.version, sizeof o.version, o.why,
                 sizeof o.why))
    return finish(kFailed);
  char buf[1400];
  if (stamp_current(stamp_read(stamp_path, buf, sizeof buf), version_code, o.renderer, o.version))
    return finish(kCurrent);
  // An old stamp names another versionCode or driver: it no longer counts, whatever comes next.
  if (unlink(stamp_path) != 0 && errno != ENOENT) {
    snprintf(o.why, sizeof o.why, "the old stamp cannot be removed: %s", strerror(errno));
    return finish(kFailed);
  }
  if (stop != nullptr && stop->now()) return finish(kStopped);
  p->phase.store(kList);
  if (!io.make_list(io.ctx, &o.jobs, &o.undecoded, o.why, sizeof o.why)) return finish(kFailed);
  p->phase.store(kLink);
  o.ran = run_pool(threads, o.jobs, io.worker, p, stop);
  o.failed = p->failed.load();
  if (stop != nullptr && stop->now() && o.ran < o.jobs) {
    snprintf(o.why, sizeof o.why, "stopped after %u of %u", o.ran, o.jobs);
    return finish(kStopped);
  }
  if (o.ran == 0 && o.jobs > 0) {
    snprintf(o.why, sizeof o.why, "no worker started");
    return finish(kFailed);
  }
  if (o.ran < o.jobs || o.failed > 0 || o.undecoded > 0) {
    snprintf(o.why, sizeof o.why, "%u of %u ran, %u failed, %u materials undecoded", o.ran, o.jobs,
             o.failed, o.undecoded);
    return finish(kIncomplete);
  }
  char text[1200];
  if (o.jobs == 0 || !stamp_text(text, sizeof text, version_code, o.renderer, o.version, o.jobs) ||
      !stamp_write(stamp_path, text)) {
    snprintf(o.why, sizeof o.why, "%s",
             o.jobs == 0 ? "the list is empty" : "the stamp cannot be written");
    return finish(kIncomplete);
  }
  return finish(kComplete);
}

}  // namespace shader_prep
