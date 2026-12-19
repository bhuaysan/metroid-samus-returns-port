// The program list linked before play, without the platform (shader_link.h): the driver's strings
// from a context made for them; the list (shaderlist.h) from the RomFS the run will read; each
// program linked by fshader::prelink under the key a draw looks up, and with Args::pairs each
// linked pair by fshader::prelink_pair.
// ASSUMPTION: the driver links in several contexts of one share group at once without
// serialising them; flips if the first start's log shows the links' wall time near their sum.
#include "shader_link.h"

#include <GLES3/gl32.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <new>

#include "app_log.h"
#include "fshader.h"
#include "preload_keys.h"
#include "private_dir.h"
#include "shaderlist.h"
#include "vshader.h"

namespace shader_link {

namespace {

using shader_prep::kThreads;

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

struct Device {
  Egl egl = {};
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLConfig config = nullptr;
  bool pbuffer = true;  // the config has pbuffers; false: contexts current on no surface
  EGLContext root = EGL_NO_CONTEXT;
  EGLSurface root_surface = EGL_NO_SURFACE;
  EGLContext ctx[kThreads] = {};
  EGLSurface surface[kThreads] = {};
  const char* romfs = nullptr;  // "<path>:<offset>:<size>"
  const char* vertex_path = nullptr;  // the list's vertex program path in the RomFS
  shaderlist::List* list = nullptr;
  bool pairs = false;               // Args::pairs
  const uint64_t* seen = nullptr;   // Args::seen
  uint32_t nseen = 0;
  uint32_t* instance = nullptr;     // the list's entries whose instanced pairs are linked
  uint32_t ninstance = 0;
  char* instanced[kThreads] = {};   // each worker's text of the instanced variant (job())
  bool instanced_made[kThreads] = {};
  std::atomic<uint32_t> linked{0}, cached{0};
  std::atomic<uint32_t> pairs_linked{0}, pairs_cached{0};
  // The keys of the vertex programs (jobs 0 and 1) and of the list's first fragment programs
  // (jobs 2 to 2 + kFragmentKeys - 1), 0 while not linked or loaded: prepare()'s key files.
  static constexpr uint32_t kFragmentKeys = 4;
  std::atomic<uint64_t> key[2 + kFragmentKeys] = {};
  double list_ms = 0, link_from = 0;
};

// A 16x16 pbuffer (or no surface, d.pbuffer false) and a context of the platform's in `share`'s
// group, current on this thread.
bool make_current(Device& d, EGLContext share, EGLContext* ctx, EGLSurface* surface) {
  const EGLint sa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  *surface = d.pbuffer ? eglCreatePbufferSurface(d.display, d.config, sa) : EGL_NO_SURFACE;
  *ctx = *surface != EGL_NO_SURFACE || !d.pbuffer ? d.egl.context(d.display, d.config, share)
                                                  : EGL_NO_CONTEXT;
  if (*ctx != EGL_NO_CONTEXT && eglMakeCurrent(d.display, *surface, *surface, *ctx)) return true;
  if (*ctx != EGL_NO_CONTEXT) eglDestroyContext(d.display, *ctx);
  if (*surface != EGL_NO_SURFACE) eglDestroySurface(d.display, *surface);
  *ctx = EGL_NO_CONTEXT, *surface = EGL_NO_SURFACE;
  return false;
}

void release(Device& d, EGLContext* ctx, EGLSurface* surface) {
  eglMakeCurrent(d.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if (*ctx != EGL_NO_CONTEXT) eglDestroyContext(d.display, *ctx);
  if (*surface != EGL_NO_SURFACE) eglDestroySurface(d.display, *surface);
  *ctx = EGL_NO_CONTEXT, *surface = EGL_NO_SURFACE;
}

bool driver(void* c, char* renderer, size_t rs, char* version, size_t vs, char* err, size_t es) {
  Device& d = *static_cast<Device*>(c);
  d.display = d.egl.display();
  if (d.display == EGL_NO_DISPLAY || !eglInitialize(d.display, nullptr, nullptr))
    return snprintf(err, es, "no EGL display (0x%x)", eglGetError()), false;
  const EGLint ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                       EGL_NONE};
  const EGLint na[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLint n = 0;
  d.pbuffer = eglChooseConfig(d.display, ca, &d.config, 1, &n) && n == 1;
  if (!d.pbuffer && !(d.egl.no_surface && eglChooseConfig(d.display, na, &d.config, 1, &n) && n == 1))
    return snprintf(err, es, "no GLES 3 %sconfig (0x%x)", d.egl.no_surface ? "" : "pbuffer ",
                    eglGetError()), false;
  if (!make_current(d, EGL_NO_CONTEXT, &d.root, &d.root_surface))
    return snprintf(err, es, "no %s context (0x%x)", d.egl.name, eglGetError()), false;
  const char* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
  const char* v = reinterpret_cast<const char*>(glGetString(GL_VERSION));
  const bool ok = r != nullptr && v != nullptr;
  if (ok) snprintf(renderer, rs, "%s", r), snprintf(version, vs, "%s", v);
  else snprintf(err, es, "no GL_RENDERER or GL_VERSION");
  // The first context stays (the workers' share group) but is current nowhere.
  eglMakeCurrent(d.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  return ok;
}

// The list's entries whose instanced pairs are made: Args::seen names them, each once; every
// entry when no table is given (nullptr or nseen 0) or when one of its names is not in the list,
// because the table is then of another translation or another list, and which of its pairs the
// game draws is not known.
bool choose_instanced(Device& d) {
  const uint32_t n = d.list->size();
  d.instance = static_cast<uint32_t*>(malloc((n + 1) * sizeof *d.instance));
  if (d.instance == nullptr) return false;
  if (d.seen != nullptr)
    for (uint32_t i = 0; i < n; ++i)
      for (uint32_t k = 0; k < d.nseen; ++k)
        if ((*d.list)[i].glsl_hash == d.seen[k]) {
          d.instance[d.ninstance++] = i;
          break;
        }
  if (d.nseen == 0 || d.ninstance != d.nseen) {
    LOG("shader list: %u of the %u programs seen instanced are not in it: every instanced pair "
        "is linked", d.nseen - d.ninstance, d.nseen);
    for (uint32_t i = 0; i < n; ++i) d.instance[i] = i;
    d.ninstance = n;
  }
  LOG("shader list: %u pairs, %u of them instanced", n + d.ninstance, d.ninstance);
  return true;
}

// The list from the RomFS spec "<path>:<offset>:<size>" (decimal or 0x hex), logged at start.
bool make_list(void* c, uint32_t* jobs, uint32_t* undecoded, char* err, size_t es) {
  Device& d = *static_cast<Device*>(c);
  char spec[1300];
  if (size_t(snprintf(spec, sizeof spec, "%s", d.romfs)) >= sizeof spec)
    return snprintf(err, es, "the RomFS spec is too long"), false;
  shaderlist::RomFs fs = {-1, 0, 0};
  char* b = strrchr(spec, ':');
  char* a = nullptr;
  if (b != nullptr) *b = 0, a = strrchr(spec, ':');
  if (a != nullptr) {
    *a = 0;
    fs.base = strtoull(a + 1, nullptr, 0);
    fs.size = strtoull(b + 1, nullptr, 0);
    fs.fd = open(spec, O_RDONLY | O_CLOEXEC);
  }
  if (fs.fd < 0 || fs.size == 0) {
    if (fs.fd >= 0) close(fs.fd);
    return snprintf(err, es, "the RomFS \"%s\" cannot be opened", spec), false;
  }
  d.list = new (std::nothrow) shaderlist::List;
  const double t0 = now_ms();
  const bool made = d.list != nullptr && d.list->make(fs, d.vertex_path, err, es);
  close(fs.fd);
  if (d.list == nullptr) return snprintf(err, es, "no memory for the list"), false;
  if (!made) return false;
  d.list_ms = now_ms() - t0;
  const shaderlist::Counts& n = d.list->counts();
  uint32_t none = 0;
  for (int s = 0; s < shaderlist::kSkips; ++s) none += d.list->skipped(shaderlist::Skip(s));
  LOG("shader list: %u programs from %u materials in %.0f ms", d.list->size(), n.rows, d.list_ms);
  LOG("shader list: %u count programs, vertex %016llx, %u of %u variants make none, %u "
      "materials undecoded, %u texture texts", d.list->count_programs(),
      (unsigned long long)d.list->vertex().glsl_hash, none, d.list->variants(), n.undecoded_rows,
      d.list->texts());
  if (n.undecoded_rows > 0)
    LOG("shader list: %u materials undecoded: the list is not whole, it is linked but not "
        "stamped", n.undecoded_rows);
  // Job 0 the vertex program, job 1 its instanced variant, then the fragment programs; with
  // d.pairs after them each fragment program's pair with the vertex program, then the pairs with
  // the instanced variant of those seen with it (pair_job()).
  if (d.pairs && !choose_instanced(d)) return snprintf(err, es, "no memory for the pairs"), false;
  *jobs = d.list->size() * (d.pairs ? 2 : 1) + d.ninstance + 2;
  *undecoded = n.undecoded_rows;
  d.link_from = now_ms();
  return true;
}

bool begin(void* c, int w) {
  Device& d = *static_cast<Device*>(c);
  if (make_current(d, d.root, &d.ctx[w], &d.surface[w])) return true;
  LOG("shaders: FAIL worker %d has no context (0x%x)", w, eglGetError());
  return false;
}

// Job `i` past the fragment programs, p = i - 2 - size: the pair of fragment program p with the
// vertex program (p < size), else of d.instance[p - size] with its instanced variant. Every plain
// pair is made, and the plain pairs come first, so a start that is cut short has made the more
// useful half.
bool pair_job(Device& d, int w, uint32_t p) {
  const uint32_t n = d.list->size();
  const bool instanced = p >= n;
  const uint32_t f = instanced ? d.instance[p - n] : p;
  const char* vertex = d.list->vertex_glsl();
  if (instanced) {
    if (!d.instanced_made[w]) {
      const uint32_t slots = vshader::instance_slots();
      d.instanced[w] = slots != 0 ? vshader::instanced_source(vertex, slots) : nullptr;
      d.instanced_made[w] = true;
    }
    vertex = d.instanced[w];
    if (vertex == nullptr) return true;  // no instanced variant on this GL (job 1): no pair
  }
  char* fragment = nullptr;
  fshader::Prelinked r = fshader::Prelinked::kFailed;
  if (d.list->glsl(f, &fragment)) {
    const uint64_t key = fshader::prelink_pair_key(vertex, fragment);
    r = fshader::prelink_pair(key, vertex, fragment);
  }
  free(fragment);
  if (r == fshader::Prelinked::kLinked) d.linked.fetch_add(1), d.pairs_linked.fetch_add(1);
  if (r == fshader::Prelinked::kCached) d.cached.fetch_add(1), d.pairs_cached.fetch_add(1);
  if (r != fshader::Prelinked::kFailed) return true;
  LOG("shaders: FAIL the pair of the %svertex program and fragment glsl %016llx (list entry %u) "
      "was not linked and saved", instanced ? "instanced " : "",
      (unsigned long long)(*d.list)[f].glsl_hash, f);
  return false;
}

bool job(void* c, int w, uint32_t i) {
  Device& d = *static_cast<Device*>(c);
  if (i >= 2 + d.list->size()) return pair_job(d, w, i - 2 - d.list->size());
  char* source = nullptr;
  const char* text = nullptr;
  uint64_t hash = 0;
  if (i == 0) {
    text = d.list->vertex_glsl(), hash = d.list->vertex().glsl_hash;
  } else if (i == 1) {
    // The variant the renderer draws repeats with (pipeline.h, repeats; vshader::instance_slots
    // on this worker's context, the device's GL as the render thread's): linked here so that the
    // first repeat in play does not link it. None on a GL without room for two instances: the
    // renderer then draws every draw by itself and never asks for it.
    const uint32_t slots = vshader::instance_slots();
    if (slots == 0) return true;
    text = source = vshader::instanced_source(d.list->vertex_glsl(), slots);
  } else {
    hash = (*d.list)[i - 2].glsl_hash;
    if (d.list->glsl(i - 2, &source)) text = source;
  }
  const fshader::Prelinked r =
      text != nullptr ? fshader::prelink(i <= 1, text) : fshader::Prelinked::kFailed;
  if (r != fshader::Prelinked::kFailed && i < 2 + Device::kFragmentKeys)
    d.key[i].store(fshader::prelink_key(i <= 1, text));
  free(source);
  if (r == fshader::Prelinked::kLinked) d.linked.fetch_add(1);
  if (r == fshader::Prelinked::kCached) d.cached.fetch_add(1);
  if (r != fshader::Prelinked::kFailed) return true;
  LOG("shaders: FAIL the %s program glsl %016llx (list entry %u) was not linked and saved",
      i == 0 ? "vertex" : i == 1 ? "instanced vertex" : "fragment", (unsigned long long)hash, i);
  return false;
}

void end(void* c, int w) {
  Device& d = *static_cast<Device*>(c);
  free(d.instanced[w]);
  d.instanced[w] = nullptr, d.instanced_made[w] = false;
  release(d, &d.ctx[w], &d.surface[w]);
  eglReleaseThread();
}

}  // namespace

shader_prep::Outcome prepare(const Args& a, shader_prep::Progress* progress,
                             const shader_prep::Stop* stop) {
  const double t0 = now_ms();
  char dir[1200], stamp[1300], why[128];
  snprintf(dir, sizeof dir, "%s/shader-cache", a.files);
  snprintf(stamp, sizeof stamp, "%s/list.stamp", dir);
  shader_prep::Outcome o = {};
  Device d;
  d.egl = a.egl;
  d.romfs = a.romfs;
  d.vertex_path = a.vertex_path;
  d.pairs = a.pairs;
  d.seen = a.seen, d.nseen = a.nseen;
  // The directory the run takes (the app's own, 0700); refused, the cache is off and nothing is
  // linked here.
  const PrivateDir pd = private_dir(dir, why, sizeof why);
  if (pd == PrivateDir::kRefused) {
    progress->reset();
    o.result = shader_prep::kFailed;
    snprintf(o.why, sizeof o.why, "the shader cache %s is refused: %s", dir, why);
    progress->phase.store(shader_prep::kDone);
  } else {
    if (pd == PrivateDir::kRepaired) LOG("repaired %s: %s, now 700", dir, why);
    fshader::set_binary_dir(dir);
    const shader_prep::Io io = {&d, driver, make_list, shader_prep::Worker{&d, begin, job, end}};
    o = shader_prep::prepare(stamp, a.version_code, kThreads, io, progress, stop);
  }
  // The vertex programs' keys into vertex.keys and the first fragment programs' into
  // fragment.keys, where a run's end writes those its draws took. A platform that draws once
  // with each vertex program before play has no run to name them yet on a first start.
  uint64_t keys[2 + Device::kFragmentKeys], old[kPreloadKeys];
  uint32_t nv = 0, nf = 0;
  for (uint32_t i = 0; i < 2 + Device::kFragmentKeys; ++i)
    if (const uint64_t k = d.key[i].load(); k != 0) (i < 2 ? keys[nv++] : keys[2 + nf++]) = k;
  char keyfile[1300];
  if (nv > 0) {
    snprintf(keyfile, sizeof keyfile, "%s/vertex.keys", dir);
    const uint32_t nold = preload_keys_read(keyfile, old, kPreloadKeys);
    if (!preload_keys_write(keyfile, keys, nv, old, nold)) LOG("shaders: %s NOT written", keyfile);
  }
  if (nf > 0) {
    snprintf(keyfile, sizeof keyfile, "%s/fragment.keys", dir);
    const uint32_t nold = preload_keys_read(keyfile, old, kPreloadKeys);
    // After a run's own: the fragment programs its draws took with them stay first.
    uint64_t all[kPreloadKeys];
    uint32_t n = 0;
    for (uint32_t i = 0; i < nold && n < kPreloadKeys; ++i) all[n++] = old[i];
    for (uint32_t i = 0; i < nf && n < kPreloadKeys; ++i) all[n++] = keys[2 + i];
    if (!preload_keys_write(keyfile, nullptr, 0, all, n)) LOG("shaders: %s NOT written", keyfile);
  }
  if (d.root != EGL_NO_CONTEXT) release(d, &d.root, &d.root_surface);
  if (d.display != EGL_NO_DISPLAY) eglReleaseThread();
  delete d.list;
  free(d.instance);
  const double ms = now_ms() - t0;
  if (o.result == shader_prep::kCurrent) {
    LOG("shaders: current for versionCode %lld, %s, %s: nothing linked (%.0f ms)",
        (long long)a.version_code, o.renderer, o.version, ms);
  } else if (o.jobs == 0) {
    LOG("shaders: %s in %.0f ms: %s", shader_prep::result_name(o.result), ms, o.why);
  } else {
    LOG("shaders: first start %s in %.0f ms (list %.0f ms, links %.0f ms on %d threads): %u "
        "programs, %u linked, %u already saved, %u failed, %u not reached; stamp %s%s%s",
        shader_prep::result_name(o.result), ms, d.list_ms, now_ms() - d.link_from, kThreads,
        o.jobs, d.linked.load(), d.cached.load(), o.failed, o.jobs - o.ran,
        o.result == shader_prep::kComplete ? "written" : "not written",
        o.why[0] != '\0' ? ": " : "", o.why);
    if (d.pairs)
      LOG("shaders: of them %u linked pairs made and %u already saved",
          d.pairs_linked.load(), d.pairs_cached.load());
  }
  return o;
}

}  // namespace shader_link
