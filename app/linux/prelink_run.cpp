// msr-linux's first-start links on the device (prelink.h run()): shader_link::prepare on a
// thread of its own, on the GBM display the run draws on, while this thread shows its progress on
// the panels and asks it to stop on a signal.
//
// The display: platform::egl_display(), the run's own (main.cpp), so the driver's GL_RENDERER and
// GL_VERSION - which the binaries' keys and the stamp hold (fshader.cpp binary_key) - are the run's,
// and no second driver instance stays loaded beside the run's (the display is not terminated:
// the run's render thread initialises the same EGLDisplay again, as on Android). Contexts by
// glcompat::create_context, the run's way (GLES 3.2, else 3.1); a pbuffer config if the display
// offers one, else no surface.
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "app_core.h"
#include "app_log.h"
#include "glcompat.h"
#include "message.h"
#include "prelink.h"
#include "preload_keys.h"
#include "shader_link.h"

namespace prelink {

namespace {

struct Job {
  shader_link::Args args;
  shader_prep::Progress progress;
  shader_prep::Stops stops;
  shader_prep::Stop stop{&stops, 1};
  shader_prep::Outcome outcome = {};
};

void* thread(void* arg) {
  Job& j = *static_cast<Job*>(arg);
  j.outcome = shader_link::prepare(j.args, &j.progress, &j.stop);
  return nullptr;
}

int64_t now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

int64_t now_us() {  // CLOCK_MONOTONIC in microseconds: the per-load times
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}

void sleep_ms(int ms) {
  const timespec t = {ms / 1000, long(ms % 1000) * 1000000};
  nanosleep(&t, nullptr);
}

// The progress is redrawn at most this often (the text changes with every link).
constexpr int kTickMs = 250;
// How long a list that is not whole says so before the run starts.
constexpr int kOutcomeMs = 5000;
constexpr char kWait[] = "Please wait";

// --- The vertex programs loaded ahead (prelink.h run) -----------------------------------------
// ASSUMPTION: the game draws with at most kMaxVertex vertex programs; flips if a run's "shader
// vertex keys" line counts more than kMaxVertex.
constexpr uint32_t kMaxVertex = 16;
constexpr int kVertexThreads = 4;
// The progress text is shown only once the loads take longer than this.
constexpr int kVertexQuietMs = 1000;

struct Vertex {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLConfig config = nullptr;
  bool pbuffer = true;
  char dir[1300] = "";
  uint64_t keys[kMaxVertex] = {};
  uint32_t n = 0;
  uint64_t fragment[kMaxVertex] = {};  // fragment.keys: the programs a vertex program is drawn with
  uint32_t nfragment = 0;
  std::atomic<uint32_t> next{0}, done{0};
  std::atomic<bool> stop{false};
  double ms[kMaxVertex] = {};
  const char* what[kMaxVertex] = {};
};

// The program of the binary under `key` (fshader.cpp's file: "PICABIN1", the GL binary format, its
// length, its bytes), made separable as the run's draws make it; 0 with *why "no file" or
// "REFUSED" (the driver's link failed).
GLuint load_program(const char* dir, uint64_t key, const char** why) {
  char path[1400];
  snprintf(path, sizeof path, "%s/%016llx.bin", dir, (unsigned long long)key);
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  *why = "no file";
  if (fd < 0) return 0;
  *why = "REFUSED";
  char head[16];
  uint32_t format = 0, length = 0;
  void* bytes = nullptr;
  GLuint p = 0;
  if (read(fd, head, 16) == 16 && memcmp(head, "PICABIN1", 8) == 0) {
    memcpy(&format, head + 8, 4);
    memcpy(&length, head + 12, 4);
    if (length > 0 && length <= (16u << 20) && (bytes = malloc(length)) != nullptr &&
        read(fd, bytes, length) == ssize_t(length)) {
      p = glCreateProgram();
      glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
      glProgramBinary(p, format, bytes, GLsizei(length));
      GLint ok = GL_FALSE;
      glGetProgramiv(p, GL_LINK_STATUS, &ok);
      if (ok != GL_TRUE) {
        glDeleteProgram(p);
        p = 0;
      }
    }
  }
  free(bytes);
  close(fd);
  while (glGetError() != GL_NO_ERROR) {
  }
  return p;
}

// The side of the texture uploaded after the draw, a 128x128 RGBA8 upload that warms the
// driver's staging path for that program.
constexpr int kWarmSide = 128;

// What a play's first texture upload after a draw with vertex program `vp` costs, paid here
// (prelink.h): one draw with `vp` and a fragment program of `v`'s list in a pipeline, as the
// run's draws bind them, into a framebuffer object, then one upload as textures.cpp's upload()
// makes it, and glFinish. True when a fragment program drew with `vp` (Mesa refuses a draw whose
// stages' interfaces do not match: GL_INVALID_OPERATION).
bool warm(const Vertex& v, GLuint vp) {
  GLuint fbo = 0, rb = 0, vao = 0, pipe = 0, tex = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 64, 64);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  glViewport(0, 0, 64, 64);
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenProgramPipelines(1, &pipe);
  glBindProgramPipeline(pipe);
  glUseProgramStages(pipe, GL_VERTEX_SHADER_BIT, vp);
  bool drawn = false;
  while (glGetError() != GL_NO_ERROR) {
  }
  for (uint32_t i = 0; !drawn && i < v.nfragment; ++i) {
    const char* why;
    const GLuint fp = load_program(v.dir, v.fragment[i], &why);
    if (fp == 0) continue;
    glUseProgramStages(pipe, GL_FRAGMENT_SHADER_BIT, fp);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    drawn = glGetError() == GL_NO_ERROR;
    if (drawn) {
      uint8_t* px = static_cast<uint8_t*>(calloc(size_t(kWarmSide) * kWarmSide, 4));
      glGenTextures(1, &tex);
      glBindTexture(GL_TEXTURE_2D, tex);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, kWarmSide, kWarmSide);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      if (px != nullptr)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kWarmSide, kWarmSide, GL_RGBA, GL_UNSIGNED_BYTE,
                        px);
      glFinish();
      free(px);
    }
    glUseProgramStages(pipe, GL_FRAGMENT_SHADER_BIT, 0);
    glDeleteProgram(fp);
  }
  glBindProgramPipeline(0);
  glDeleteProgramPipelines(1, &pipe);
  glDeleteTextures(1, &tex);
  glBindVertexArray(0);
  glDeleteVertexArrays(1, &vao);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteRenderbuffers(1, &rb);
  while (glGetError() != GL_NO_ERROR) {
  }
  return drawn;
}

constexpr char kDrawn[] = "loaded and drawn";

// One vertex program loaded, warmed and deleted: what it leaves is Mesa's shader cache filled.
const char* load_vertex(const Vertex& v, uint64_t key) {
  const char* what;
  const GLuint p = load_program(v.dir, key, &what);
  if (p == 0) return what;
  what = warm(v, p) ? kDrawn : "loaded, NOT drawn (no fragment program fits)";
  glDeleteProgram(p);
  return what;
}

// A worker: its own context (a 16x16 pbuffer, or no surface), the next key until none is left.
// A worker without a context loads nothing; its keys are logged as not loaded.
void* vertex_thread(void* arg) {
  Vertex& v = *static_cast<Vertex*>(arg);
  const EGLint sa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  EGLSurface s = v.pbuffer ? eglCreatePbufferSurface(v.display, v.config, sa) : EGL_NO_SURFACE;
  EGLContext c = s != EGL_NO_SURFACE || !v.pbuffer
                     ? glcompat::create_context(v.display, v.config, EGL_NO_CONTEXT)
                     : EGL_NO_CONTEXT;
  const bool current = c != EGL_NO_CONTEXT && eglMakeCurrent(v.display, s, s, c);
  for (uint32_t i; !v.stop.load() && (i = v.next.fetch_add(1)) < v.n;) {
    const int64_t t0 = now_us();
    v.what[i] = current ? load_vertex(v, v.keys[i]) : "no context";
    v.ms[i] = double(now_us() - t0) / 1000.0;
    v.done.fetch_add(1);
  }
  eglMakeCurrent(v.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if (c != EGL_NO_CONTEXT) eglDestroyContext(v.display, c);
  if (s != EGL_NO_SURFACE) eglDestroySurface(v.display, s);
  return nullptr;
}

}  // namespace

shader_prep::Outcome run(kms::Device* device, const kms::Panel panels[2], const char* files,
                         const char* romfs, const char* image, const std::atomic<int>* signal) {
  Job j;
  char spec[1300], code[1300];
  const int64_t id = build_id("/proc/self/exe");
  if (id == 0 || !romfs_spec(files, romfs, spec, sizeof spec) ||
      size_t(snprintf(code, sizeof code, "%s/%s", files, image)) >= sizeof code) {
    j.outcome.result = shader_prep::kFailed;
    snprintf(j.outcome.why, sizeof j.outcome.why, "%s",
             id == 0 ? "msr-linux cannot read itself (/proc/self/exe)" : "a path is too long");
    LOG("shaders: failed: %s: nothing linked ahead", j.outcome.why);
    return j.outcome;
  }
  j.args = shader_link::Args{files, spec, code, id,
                             shader_link::Egl{platform::egl_display, glcompat::create_context,
                                              "GLES 3", true},
                             false};
  pthread_t t;
  if (pthread_create(&t, nullptr, thread, &j) != 0) {
    j.outcome.result = shader_prep::kFailed;
    snprintf(j.outcome.why, sizeof j.outcome.why, "no thread for the links");
    LOG("shaders: failed: %s: nothing linked ahead", j.outcome.why);
    return j.outcome;
  }
  message::Board board;
  bool tried = false;
  const int64_t t0 = now_ms();
  char top[1200], last[1200] = "";
  while (j.progress.phase.load() != shader_prep::kDone) {
    if (signal->load() != 0) j.stops.ask(1);
    const uint32_t phase = j.progress.phase.load();
    // The board from the list on: a current stamp shows nothing (Main.java's rule).
    if (!tried && (phase == shader_prep::kList || phase == shader_prep::kLink)) {
      tried = true;
      char err[256];
      if (!message::board_open(device, panels, &board, err, sizeof err))
        LOG("shaders: the progress is not shown: %s", err);
    }
    if (board.open) {
      progress_text(phase, j.progress.done.load(), j.progress.total.load(),
                    int((now_ms() - t0) / 1000), top, sizeof top);
      if (strcmp(top, last) != 0) {
        message::board_draw(&board, panels, top, kWait);
        snprintf(last, sizeof last, "%s", top);
      }
    }
    sleep_ms(kTickMs);
  }
  pthread_join(t, nullptr);
  // The links' memory peak, logged for the device's memory budget (cli.h kPreloadReserveMb).
  if (FILE* f = fopen("/proc/self/status", "re")) {
    char line[128];
    while (fgets(line, sizeof line, f) != nullptr)
      if (strncmp(line, "VmHWM:", 6) == 0 || strncmp(line, "VmRSS:", 6) == 0)
        LOG("shaders: after the links %.*s", int(strcspn(line, "\n")), line);
    fclose(f);
  }
  // The vertex programs of vertex.keys, loaded once (prelink.h).
  Vertex* v = new Vertex();
  char vkeys[1400];
  snprintf(v->dir, sizeof v->dir, "%s/shader-cache", files);
  snprintf(vkeys, sizeof vkeys, "%s/vertex.keys", v->dir);
  v->n = preload_keys_read(vkeys, v->keys, kMaxVertex);
  char fkeys[1400];
  snprintf(fkeys, sizeof fkeys, "%s/fragment.keys", v->dir);
  v->nfragment = preload_keys_read(fkeys, v->fragment, kMaxVertex);
  // The programs an earlier start drew ahead with this Mesa cache are named in the cache's own
  // folder (so a cache that is removed takes the list with it) and are left out: a start that has
  // nothing to draw ahead makes no context here, as before there was a vertex.keys.
  char done_path[1400] = "";
  uint64_t done[kMaxVertex];
  uint32_t ndone = 0;
  const uint32_t listed = v->n;
  if (const char* mesa = getenv("MESA_SHADER_CACHE_DIR"); mesa != nullptr && mesa[0] != '\0') {
    snprintf(done_path, sizeof done_path, "%s/msr-vertex.done", mesa);
    ndone = preload_keys_read(done_path, done, kMaxVertex);
    uint32_t left = 0;
    for (uint32_t i = 0; i < v->n; ++i) {
      bool is_done = false;
      for (uint32_t k = 0; k < ndone && !is_done; ++k) is_done = done[k] == v->keys[i];
      if (!is_done) v->keys[left++] = v->keys[i];
    }
    v->n = left;
  }
  if (v->n > 0 && signal->load() == 0) {
    v->display = platform::egl_display();
    const EGLint ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE,
                         EGL_PBUFFER_BIT, EGL_NONE};
    const EGLint na[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLint n = 0;
    bool ready = v->display != EGL_NO_DISPLAY && eglInitialize(v->display, nullptr, nullptr);
    if (ready) {
      v->pbuffer = eglChooseConfig(v->display, ca, &v->config, 1, &n) && n == 1;
      ready = v->pbuffer || (eglChooseConfig(v->display, na, &v->config, 1, &n) && n == 1);
    }
    if (!ready) {
      LOG("shaders: the %u vertex programs of %s are not loaded ahead: no EGL display or config "
          "(0x%x)", v->n, vkeys, eglGetError());
    } else {
      const int64_t v0 = now_ms();
      const int nt = int(v->n) < kVertexThreads ? int(v->n) : kVertexThreads;
      pthread_t vt[kVertexThreads];
      int started = 0;
      for (int k = 0; k < nt; ++k)
        if (pthread_create(&vt[k], nullptr, vertex_thread, v) == 0) ++started;
      if (started == 0) vertex_thread(v);  // no thread: here, without the text
      while (started > 0 && v->done.load() < v->n) {
        if (signal->load() != 0) v->stop.store(true);
        if (v->stop.load()) break;
        const int64_t ms = now_ms() - v0;
        if (ms >= kVertexQuietMs) {
          if (!board.open && !tried) {
            tried = true;
            char err[256];
            if (!message::board_open(device, panels, &board, err, sizeof err))
              LOG("shaders: the progress is not shown: %s", err);
          }
          if (board.open) {
            vertex_text(v->done.load(), v->n, int(ms / 1000), top, sizeof top);
            if (strcmp(top, last) != 0) {
              message::board_draw(&board, panels, top, kWait);
              snprintf(last, sizeof last, "%s", top);
            }
          }
        }
        sleep_ms(50);
      }
      for (int k = 0; k < started; ++k) pthread_join(vt[k], nullptr);
      for (uint32_t i = 0; i < v->n; ++i)
        LOG("shaders: vertex program %016llx.bin %s ahead in %.1f ms",
            (unsigned long long)v->keys[i], v->what[i] != nullptr ? v->what[i] : "not tried",
            v->ms[i]);
      LOG("shaders: %u vertex programs of %s loaded ahead in %lld ms on %d threads", v->n, vkeys,
          (long long)(now_ms() - v0), started);
      uint64_t drawn[kMaxVertex];
      uint32_t ndrawn = 0;
      for (uint32_t i = 0; i < v->n; ++i)
        if (v->what[i] != nullptr && strcmp(v->what[i], kDrawn) == 0) drawn[ndrawn++] = v->keys[i];
      if (done_path[0] != '\0' && ndrawn > 0 &&
          !preload_keys_write(done_path, drawn, ndrawn, done, ndone))
        LOG("shaders: %s NOT written: the next start draws them ahead again", done_path);
    }
  } else if (v->n == 0) {
    LOG("shaders: no vertex programs to load ahead (%s names %u, %u of them drawn ahead by an "
        "earlier start: %s)", vkeys, listed, listed, done_path[0] != '\0' ? done_path : "-");
  }
  delete v;

  char why[1200];
  outcome_text(j.outcome, why, sizeof why);
  if (why[0] != '\0' && j.outcome.result != shader_prep::kStopped && signal->load() == 0) {
    char err[256];
    if (!board.open && !message::board_open(device, panels, &board, err, sizeof err))
      LOG("shaders: the outcome is not shown: %s", err);
    message::board_draw(&board, panels, why, "The game starts in a moment");
    for (int ms = 0; ms < kOutcomeMs && signal->load() == 0; ms += kTickMs) sleep_ms(kTickMs);
  }
  message::board_close(device, &board);
  return j.outcome;
}

}  // namespace prelink
