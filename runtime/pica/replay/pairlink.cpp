// The pair thread (pairlink.h).
#include "pairlink.h"

#include <EGL/egl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <condition_variable>
#include <mutex>

#include "fshader.h"
#include "glcompat.h"

namespace pairlink {

namespace {

struct Job {
  uint64_t key;
  char* vertex;
  char* fragment;
};

std::mutex g_mu;  // everything below but g_log
std::condition_variable g_cv;
pthread_t g_thread;
bool g_running = false, g_stopping = false;
EGLDisplay g_display = EGL_NO_DISPLAY;
uint32_t g_delay_ms = 0;
Job* g_jobs = nullptr;  // FIFO: [g_head, g_n)
uint32_t g_head = 0, g_n = 0, g_cap = 0;
uint64_t* g_keys = nullptr;  // every key queued since start
uint32_t g_nkeys = 0, g_capkeys = 0;
Counts g_counts = {};
std::atomic<Log> g_log{nullptr};

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

template <typename T>
bool grow(T** list, uint32_t n, uint32_t* cap) {
  if (n < *cap) return true;
  const uint32_t c = *cap ? 2 * *cap : 64;
  T* l = static_cast<T*>(realloc(*list, c * sizeof **list));
  if (l == nullptr) return false;
  *list = l, *cap = c;
  return true;
}

void log(uint64_t key, double ms, bool ok) {
  if (const Log l = g_log.load()) l(key, ms, ok);
}

// A GLES 3 context of its own on the display, current on this thread: on a 16x16 pbuffer, or on
// no surface (EGL_KHR_surfaceless_context) where no pbuffer config is offered.
bool make_current(EGLDisplay d, EGLContext* ctx, EGLSurface* surface) {
  eglBindAPI(EGL_OPENGL_ES_API);
  const EGLint pa[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                       EGL_OPENGL_ES3_BIT, EGL_NONE};
  const EGLint na[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLConfig config = nullptr;
  EGLint n = 0;
  const bool pbuffer = eglChooseConfig(d, pa, &config, 1, &n) && n == 1;
  if (!pbuffer && !(eglChooseConfig(d, na, &config, 1, &n) && n == 1)) return false;
  const EGLint sa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  *surface = pbuffer ? eglCreatePbufferSurface(d, config, sa) : EGL_NO_SURFACE;
  *ctx = glcompat::create_context(d, config, EGL_NO_CONTEXT);
  if (*ctx != EGL_NO_CONTEXT && eglMakeCurrent(d, *surface, *surface, *ctx)) return true;
  if (*ctx != EGL_NO_CONTEXT) eglDestroyContext(d, *ctx);
  if (*surface != EGL_NO_SURFACE) eglDestroySurface(d, *surface);
  *ctx = EGL_NO_CONTEXT, *surface = EGL_NO_SURFACE;
  return false;
}

void* run(void*) {
  // The lowest priority, and every core the process may use.
  setpriority(PRIO_PROCESS, 0, 19);
  cpu_set_t all;
  if (sched_getaffinity(getpid(), sizeof all, &all) == 0) sched_setaffinity(0, sizeof all, &all);
  EGLContext ctx = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  if (!make_current(g_display, &ctx, &surface)) {
    log(0, 0, false);
    return nullptr;
  }
  std::unique_lock<std::mutex> l(g_mu);
  while (true) {
    g_cv.wait(l, [] { return g_stopping || g_head < g_n; });
    if (g_stopping) break;
    const Job j = g_jobs[g_head++];
    l.unlock();
    if (g_delay_ms != 0) usleep(g_delay_ms * 1000u);
    const double t0 = now_ms();
    const fshader::Prelinked r = fshader::prelink_pair(j.key, j.vertex, j.fragment);
    const double ms = now_ms() - t0;
    free(j.vertex);
    free(j.fragment);
    log(j.key, ms, r != fshader::Prelinked::kFailed);
    l.lock();
    if (r == fshader::Prelinked::kFailed) {
      ++g_counts.failed;
    } else {
      ++g_counts.linked;
      g_counts.ms_sum += ms;
      if (ms > g_counts.ms_max) g_counts.ms_max = ms;
    }
  }
  l.unlock();
  eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroyContext(g_display, ctx);
  if (surface != EGL_NO_SURFACE) eglDestroySurface(g_display, surface);
  eglReleaseThread();
  return nullptr;
}

}  // namespace

bool start(void* display, uint32_t delay_ms, char* why, size_t why_size) {
  std::lock_guard<std::mutex> l(g_mu);
  if (g_running) return snprintf(why, why_size, "the pair thread runs already"), false;
  g_display = static_cast<EGLDisplay>(display);
  g_delay_ms = delay_ms;
  g_stopping = false;
  g_head = g_n = g_nkeys = 0;
  g_counts = {};
  const int e = pthread_create(&g_thread, nullptr, run, nullptr);
  if (e != 0) return snprintf(why, why_size, "no thread: %s", strerror(e)), false;
  g_running = true;
  return true;
}

void stop() {
  {
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_running) return;
    g_stopping = true;
  }
  g_cv.notify_all();
  pthread_join(g_thread, nullptr);
  std::lock_guard<std::mutex> l(g_mu);
  for (uint32_t i = g_head; i < g_n; ++i) free(g_jobs[i].vertex), free(g_jobs[i].fragment);
  g_counts.dropped = g_n - g_head;
  g_head = g_n = 0;
  g_running = false;
}

void queue(uint64_t key, const char* vertex, const char* fragment) {
  {
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_running || g_stopping) return;
    for (uint32_t i = 0; i < g_nkeys; ++i)
      if (g_keys[i] == key) return;
    // The FIFO's consumed front is reused once it is empty.
    if (g_head == g_n) g_head = g_n = 0;
    if (!grow(&g_keys, g_nkeys, &g_capkeys) || !grow(&g_jobs, g_n, &g_cap)) return;
    char* v = strdup(vertex);
    char* f = strdup(fragment);
    if (v == nullptr || f == nullptr) {
      free(v), free(f);
      return;
    }
    g_keys[g_nkeys++] = key;
    g_jobs[g_n++] = {key, v, f};
    ++g_counts.queued;
  }
  g_cv.notify_one();
}

void set_log(Log log) { g_log.store(log); }

Counts counts() {
  std::lock_guard<std::mutex> l(g_mu);
  return g_counts;
}

}  // namespace pairlink
