// The replay's fragment shaders (fshader.h).
#include "fshader.h"

#include <GLES3/gl32.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <initializer_list>

#include "profile.h"

namespace fshader {

namespace {

char g_binary_dir[1024] = "";
std::atomic<LinkLog> g_link_log{nullptr};
std::atomic<PairLog> g_pair_log{nullptr};
std::atomic<LoadLog> g_load_log{nullptr};
std::atomic<PairQueue> g_pair_queue{nullptr};
// Raised (release) after each pair prelink_pair() saved: a cache with a pending pair looks for
// binaries again only when it changed (acquire: the file's rename is seen before the count).
std::atomic<uint32_t> g_pairs_ready{0};

// The linked pairs preload() loaded and no draw has taken yet: render thread only (preload,
// load_binary's draw loads and preload_drop all run there, on the one context that owns them).
struct Preloaded {
  uint64_t key;
  GLuint program;
};
Preloaded* g_preloaded = nullptr;
uint32_t g_npreloaded = 0;

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

uint64_t fnv(uint64_t h, const void* p, size_t bytes) {
  for (size_t b = 0; b < bytes; ++b) h = (h ^ static_cast<const uint8_t*>(p)[b]) * 0x100000001B3u;
  return h;
}

// A saved binary: "PICABIN1", the GL binary format, its length, then its bytes.
constexpr char kMagic[8] = {'P', 'I', 'C', 'A', 'B', 'I', 'N', '1'};

void binary_path(char* path, size_t size, uint64_t key) {
  snprintf(path, size, "%s/%016llx.bin", g_binary_dir, (unsigned long long)key);
}

// A separate program from the binary saved under `key`, or 0. The program is made separable
// before the binary is loaded, and one that does not come back separable is refused. With
// `separable` false (a linked pair) the flag is left off, and a program that comes back separable
// is refused. With `stage` (a draw's load, Cache's) a file that is there is told to
// set_load_log's log.
GLuint load_binary(uint64_t key, bool separable_wanted = true, const char* stage = nullptr) {
  // A linked pair preload() loaded before play is handed over instead of read again (a draw's
  // load only: `stage` set, on the render thread whose context preloaded it).
  if (stage != nullptr && !separable_wanted)
    for (uint32_t i = 0; i < g_npreloaded; ++i)
      if (g_preloaded[i].key == key) {
        const GLuint p = g_preloaded[i].program;
        g_preloaded[i] = g_preloaded[--g_npreloaded];
        if (const LoadLog log = g_load_log.load())
          log(strcmp(stage, "linked") == 0 ? "linked, preloaded" : "linked late, preloaded", key,
              0.0, true);
        return p;
      }
  char path[1200];
  binary_path(path, sizeof path, key);
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return 0;
  const double t0 = now_ms();
  char head[16];
  uint32_t format = 0, length = 0;
  void* bytes = nullptr;
  GLuint p = 0;
  if (read(fd, head, 16) == 16 && memcmp(head, kMagic, 8) == 0) {
    memcpy(&format, head + 8, 4);
    memcpy(&length, head + 12, 4);
    if (length > 0 && length <= (16u << 20) && (bytes = malloc(length)) != nullptr &&
        read(fd, bytes, length) == ssize_t(length)) {
      p = glCreateProgram();
      if (separable_wanted) glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
      glProgramBinary(p, format, bytes, GLsizei(length));
      GLint ok = GL_FALSE, separable = GL_FALSE;
      glGetProgramiv(p, GL_LINK_STATUS, &ok);
      glGetProgramiv(p, GL_PROGRAM_SEPARABLE, &separable);
      if (ok != GL_TRUE || separable != (separable_wanted ? GL_TRUE : GL_FALSE)) {
        glDeleteProgram(p);
        p = 0;
      }
    }
  }
  free(bytes);
  close(fd);
  while (glGetError() != GL_NO_ERROR) {
  }  // clear any error a refused binary left pending: handled here, not a draw failure
  if (stage != nullptr)
    if (const LoadLog log = g_load_log.load()) log(stage, key, now_ms() - t0, p != 0);
  return p;
}

// True when the binary saved under `key` loads as a whole program (load_binary: the magic, the
// whole length read, the driver's link status and the separable flag), which is then deleted. A
// file cut short or empty - a power loss after save_binary's rename, below - is not: prelink and
// prelink_pair then link and save it again instead of trusting its name.
bool binary_loads(uint64_t key, bool separable_wanted) {
  const GLuint p = load_binary(key, separable_wanted);
  if (p == 0) return false;
  glDeleteProgram(p);
  return true;
}

// Writes the program's binary through <file>.part and a rename: a kill leaves the old file or the
// new one under the name, never a part of one
// (https://man7.org/linux/man-pages/man2/rename.2.html, listed in docs/reference/SOURCES.md).
// Not synced (fsync(2)) on purpose - save_binary runs on the render thread in play: after a power
// loss the name may hold a short or empty file, which every reader refuses (load_binary checks
// the length and the driver's link) and links again: a link in play, logged, never a failed run
// (tests/pica/g_prelink.cpp).
void save_binary(GLuint p, uint64_t key) {
  GLint length = 0;
  glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &length);
  if (length <= 0) return;
  void* bytes = malloc(size_t(length));
  if (bytes == nullptr) return;
  GLenum format = 0;
  GLsizei got = 0;
  glGetProgramBinary(p, length, &got, &format, bytes);
  char path[1200], part[1210];
  binary_path(path, sizeof path, key);
  snprintf(part, sizeof part, "%s.part", path);
  const int fd = got > 0 ? open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
  if (fd >= 0) {
    char head[16];
    const uint32_t f = format, n = uint32_t(got);
    memcpy(head, kMagic, 8);
    memcpy(head + 8, &f, 4);
    memcpy(head + 12, &n, 4);
    const bool ok = write(fd, head, 16) == 16 && write(fd, bytes, n) == ssize_t(n);
    if (close(fd) == 0 && ok) rename(part, path);   // whole or not at all
    else unlink(part);
  }
  free(bytes);
}

// The binary cache's key of a stage program: its stage's name, `hash` (the FNV-1a of its GLSL),
// the driver's strings.
uint64_t binary_key(const char* stage, uint64_t hash) {
  uint64_t k = fnv(0xCBF29CE484222325u, stage, strlen(stage) + 1);
  k = fnv(k, &hash, 8);
  for (GLenum name : {GLenum(GL_RENDERER), GLenum(GL_VERSION)}) {
    const char* t = reinterpret_cast<const char*>(glGetString(name));
    if (t != nullptr) k = fnv(k, t, strlen(t) + 1);
  }
  return k;
}

// The binary cache's key of a linked pair: both stages' GLSL by their FNV-1a hashes.
uint64_t pair_binary_key(uint64_t vhash, uint64_t fhash) {
  uint64_t pair = fnv(0xCBF29CE484222325u, &vhash, 8);
  pair = fnv(pair, &fhash, 8);
  return binary_key("linked", pair);
}

// A separate program of `shader` (compiled), linked; 0 and the info log on stderr when it does
// not link. The shader is detached again: the program keeps its executable (glUseProgram,
// https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glUseProgram.xhtml, listed in
// docs/reference/SOURCES.md: none of these operations "will affect the executables").
GLuint link_separate(GLuint shader, bool retrievable, const char* what) {
  const GLuint p = glCreateProgram();
  glProgramParameteri(p, GL_PROGRAM_SEPARABLE, GL_TRUE);
  if (retrievable) glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
  glAttachShader(p, shader);
  glLinkProgram(p);
  glDetachShader(p, shader);
  GLint ok = GL_FALSE;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (ok == GL_TRUE) return p;
  char log[1024] = "";
  glGetProgramInfoLog(p, sizeof log, nullptr, log);
  fprintf(stderr, "pica-replay: the %s shader does not link alone: %s\n", what, log);
  glDeleteProgram(p);
  return 0;
}

// The fragment shader of `source`, compiled; 0 and the info log on stderr when it does not.
GLuint compile_fragment(const char* source) {
  const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(fs, 1, &source, nullptr);
  glCompileShader(fs);
  GLint ok = GL_FALSE;
  glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
  if (ok == GL_TRUE) return fs;
  char log[1024] = "";
  glGetShaderInfoLog(fs, sizeof log, nullptr, log);
  fprintf(stderr, "pica-replay: the combiner translation does not compile: %s\n", log);
  glDeleteShader(fs);
  return 0;
}

// The program of vertex shader `vs` and fragment shader `fs` (both compiled), linked into one
// (not separable); 0 and the info log on stderr when it does not link. Both are detached again,
// as in link_separate().
GLuint link_pair(GLuint vs, GLuint fs, bool retrievable) {
  const GLuint p = glCreateProgram();
  if (retrievable) glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glLinkProgram(p);
  glDetachShader(p, vs);
  glDetachShader(p, fs);
  GLint ok = GL_FALSE;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (ok == GL_TRUE) return p;
  char log[1024] = "";
  glGetProgramInfoLog(p, sizeof log, nullptr, log);
  fprintf(stderr, "pica-replay: the vertex and fragment shaders do not link: %s\n", log);
  glDeleteProgram(p);
  return 0;
}

template <typename T>
void grow(T** list, uint32_t n, uint32_t* cap) {
  if (n < *cap) return;
  *cap = *cap ? 2 * *cap : 8;
  *list = static_cast<T*>(realloc(*list, *cap * sizeof **list));
  if (*list == nullptr) abort();
}

}  // namespace

void set_binary_dir(const char* dir) {
  snprintf(g_binary_dir, sizeof g_binary_dir, "%s", dir != nullptr ? dir : "");
}

bool binary_dir_set() { return g_binary_dir[0] != '\0'; }

void set_link_log(LinkLog log) { g_link_log.store(log); }

void set_pair_log(PairLog log) { g_pair_log.store(log); }

void set_load_log(LoadLog log) { g_load_log.store(log); }

void set_pair_queue(PairQueue queue) { g_pair_queue.store(queue); }

Prelinked prelink_pair(uint64_t key, const char* vertex, const char* fragment) {
  if (g_binary_dir[0] == '\0') return Prelinked::kFailed;
  char path[1200];
  binary_path(path, sizeof path, key);
  if (binary_loads(key, false)) return Prelinked::kCached;
  const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
  glShaderSource(vs, 1, &vertex, nullptr);
  glCompileShader(vs);
  GLint ok = GL_FALSE;
  glGetShaderiv(vs, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[1024] = "";
    glGetShaderInfoLog(vs, sizeof log, nullptr, log);
    fprintf(stderr, "pica-replay: the vertex shader of a queued pair does not compile: %s\n", log);
  }
  const GLuint fs = ok == GL_TRUE ? compile_fragment(fragment) : 0;
  const GLuint p = fs != 0 ? link_pair(vs, fs, true) : 0;
  glDeleteShader(vs);
  if (fs != 0) glDeleteShader(fs);
  if (p == 0) return Prelinked::kFailed;
  save_binary(p, key);
  glDeleteProgram(p);
  if (access(path, F_OK) != 0) return Prelinked::kFailed;
  g_pairs_ready.fetch_add(1, std::memory_order_release);
  return Prelinked::kLinked;
}

uint64_t prelink_pair_key(const char* vertex, const char* fragment) {
  return pair_binary_key(fnv(0xCBF29CE484222325u, vertex, strlen(vertex)),
                         fnv(0xCBF29CE484222325u, fragment, strlen(fragment)));
}

uint64_t prelink_key(bool vertex, const char* source) {
  return binary_key(vertex ? "vertex" : "fragment",
                    fnv(0xCBF29CE484222325u, source, strlen(source)));
}

Prelinked prelink(bool vertex, const char* source) {
  if (g_binary_dir[0] == '\0') return Prelinked::kFailed;
  const char* stage = vertex ? "vertex" : "fragment";
  const uint64_t key = binary_key(stage, fnv(0xCBF29CE484222325u, source, strlen(source)));
  char path[1200];
  binary_path(path, sizeof path, key);
  if (binary_loads(key, true)) return Prelinked::kCached;
  const GLuint s = glCreateShader(vertex ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
  glShaderSource(s, 1, &source, nullptr);
  glCompileShader(s);
  GLint ok = GL_FALSE;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  GLuint p = 0;
  if (ok != GL_TRUE) {
    char log[1024] = "";
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    fprintf(stderr, "pica-replay: the %s shader to prelink does not compile: %s\n", stage, log);
  } else {
    p = link_separate(s, true, stage);
  }
  glDeleteShader(s);
  if (p == 0) return Prelinked::kFailed;
  save_binary(p, key);
  glDeleteProgram(p);
  return access(path, F_OK) == 0 ? Prelinked::kLinked : Prelinked::kFailed;
}

Cache::~Cache() {
  for (uint32_t i = 0; i < n_; ++i) glDeleteProgramPipelines(1, &entries_[i].program.pipeline);
  for (uint32_t i = 0; i < nv_; ++i) glDeleteProgram(vertex_[i].program);
  for (uint32_t i = 0; i < nf_; ++i) glDeleteProgram(fragment_[i].program);
  for (uint32_t i = 0; i < np_; ++i) glDeleteProgram(pairs_[i].program);
  for (uint32_t i = 0; i < nretired_; ++i) glDeleteProgramPipelines(1, &retired_[i]);
  free(pairs_);
  free(pending_);
  free(retired_);
  free(entries_);
  free(vertex_);
  free(fragment_);
}

uint32_t Cache::get(const pica::Combiner& c, const pica::VshConfig& v, uint32_t vs,
                    const char* textures, Program* program, uint8_t alpha_func,
                    uint8_t count, vshader::Cache* vs_cache, bool linked, bool w_buffer) {
  *program = {};
  // The key: 64-bit FNV-1a over the vertex shader, the stages, the sources read, the colour's
  // outputs when a stage reads it, the buffer inputs when a stage reads the buffer, the alpha
  // test's function and the texture text; the constants and the alpha test's reference are
  // uniforms.
  uint64_t key = 0xCBF29CE484222325u;
  auto add = [&key](const void* p, size_t bytes) {
    for (size_t b = 0; b < bytes; ++b)
      key = (key ^ static_cast<const uint8_t*>(p)[b]) * 0x100000001B3u;
  };
  add(&vs, 4);
  add(c.stage, sizeof c.stage);
  add(&c.sources, 4);
  add(&c.fog, 1);
  if (c.sources & 1u << pica::kSrcPrimary) add(v.colour, 4);
  // The buffer inputs when a stage reads the buffer (its colour is a uniform).
  if (c.sources & 1u << pica::kSrcPreviousBuffer) add(c.buffer_input, 2);
  // Source 1 is the lighting's colour, a uniform, present only where c.lit is set: keyed only
  // then, so that every other draw's key stays as it was.
  if (c.lit) add(&c.lit, 1);
  // The texture sources read as (0, 0, 0, 0) (a unit that is off), only where there are any;
  // sources 1 and 2 with lighting off were already the same text (vec4(0.0)).
  if (c.zeros & ~(1u << pica::kSrcFragPrimary | 1u << pica::kSrcFragSecondary)) add(&c.zeros, 4);
  // With it, the quaternion's outputs where they are all mapped: the text reads them then
  // (pica::combiner_glsl), the lights' values being uniforms.
  if (c.lit && (v.semantics >> 4 & 0xF) == 0xF) add(v.normquat, 4);
  // And what of the lighting the text computes (pica::Combiner::lit_shape), with the view
  // vector's outputs where it reads them; 0 for source 1 alone as before, so that those draws'
  // keys stay as they were.
  if (c.lit && c.lit_shape != pica::kLitPrimary) {
    add(&c.lit_shape, 4);
    if (pica::lit_needs_view(c.lit_shape)) add(v.view, 3);
  }
  add(&alpha_func, 1);
  add(&count, 1);  // kCountNone and kCountTagged the bytes of the bool this was (0, 1)
  // The texture text's own FNV-1a (0 for none), held for the text of the last call so a draw with
  // the same text does not hash it byte by byte. The key is this cache's own, kept in memory
  // only.
  uint64_t text_hash = 0;
  if (textures != nullptr && *textures != '\0') {
    if (text_held_ && strcmp(textures, text_) == 0) {
      text_hash = text_hash_;
    } else {
      text_hash = fnv(0xCBF29CE484222325u, textures, strlen(textures));
      text_held_ = strlen(textures) < sizeof text_;
      if (text_held_) memcpy(text_, textures, strlen(textures) + 1), text_hash_ = text_hash;
    }
  }
  add(&text_hash, 8);
  if (linked) add(&linked, 1);  // only with the `linked` flag: every other key stays as it was
  if (w_buffer) add(&w_buffer, 1);  // only in W-buffer mode: every Z-buffer key stays as it was
  for (uint32_t i = 0; i < n_; ++i) {
    if (entries_[i].key != key) continue;
    // With `linked`, an entry without a linked program is a pending pair's (no other is made).
    if (linked && entries_[i].program.linked == 0) refresh(i);
    *program = entries_[i].program;
    return pica::kNumRegs;
  }
  // A miss's translation, compile and link count as the shader stage (profile.h).
  profile::Scope build(profile::kShader);
  if (vs_cache == nullptr) return 0x111;
  char* source;
  const uint32_t stop =
      pica::combiner_glsl(c, v, textures, &source, alpha_func, count, w_buffer);
  if (stop != pica::kNumRegs) return stop;
  const bool binary = g_binary_dir[0] != '\0';
  // load_binary() consumes the errors its own calls raise, so one an earlier call of the draw
  // left pending is reported here, as a GL failure (0x111), and not swallowed with them.
  if (binary && glGetError() != GL_NO_ERROR) {
    while (glGetError() != GL_NO_ERROR) {
    }
    free(source);
    return 0x111;
  }
  if (linked) {
    const uint64_t fhash = fnv(0xCBF29CE484222325u, source, strlen(source));
    uint64_t queued = 0;
    const GLuint lp = linked_pair(vs, source, fhash, vs_cache, &queued);
    if (lp == 0 && queued != 0) {
      // Queued off the render thread (set_pair_queue): the pair's separable pipeline meanwhile,
      // the entry's program until refresh() finds the pair's binary.
      Program sp;
      const uint32_t made = separable(vs, source, binary, vs_cache, &sp);
      free(source);
      if (made != pica::kNumRegs) return made;
      grow(&pending_, npending_, &cappending_);
      // Seen one less than now: the first hit looks for the binary once, since the pair thread
      // may have saved it and raised the count before this load.
      pending_[npending_++] = {n_, vs, fhash, queued,
                               g_pairs_ready.load(std::memory_order_acquire) - 1};
      grow(&entries_, n_, &cap_);
      entries_[n_++] = {key, sp};
      *program = sp;
      return pica::kNumRegs;
    }
    free(source);
    if (lp == 0) return 0x111;
    grow(&entries_, n_, &cap_);
    entries_[n_++] = {key, {0, 0, 0, lp}};
    *program = {0, 0, 0, lp};
    return pica::kNumRegs;
  }
  const uint32_t made = separable(vs, source, binary, vs_cache, program);
  free(source);
  if (made != pica::kNumRegs) return made;
  grow(&entries_, n_, &cap_);
  entries_[n_++] = {key, *program};
  return pica::kNumRegs;
}

uint32_t Cache::separable(uint32_t vs, const char* source, bool binary, vshader::Cache* vs_cache,
                          Program* program) {
  // The vertex program: one per vertex shader object.
  GLuint vp = 0;
  for (uint32_t i = 0; i < nv_ && vp == 0; ++i)
    if (vertex_[i].key == vs) vp = vertex_[i].program;
  if (vp == 0) {
    const uint64_t hash = vs_cache->source_hash(vs);
    const uint64_t bkey = binary_key("vertex", hash);
    if (binary && hash != 0) vp = load_binary(bkey, true, "vertex");
    if (vp == 0) {
      const double t0 = now_ms();
      if (!vs_cache->ensure_compiled(vs) || (vp = link_separate(vs, binary, "vertex")) == 0)
        return 0x111;
      if (binary && hash != 0) save_binary(vp, bkey);
      if (const LinkLog log = g_link_log.load()) log("vertex", hash, bkey, now_ms() - t0);
    }
    grow(&vertex_, nv_, &capv_);
    vertex_[nv_++] = {vs, vp};
  }
  // The fragment program: one per fragment source.
  const uint64_t fhash = fnv(0xCBF29CE484222325u, source, strlen(source));
  GLuint fp = 0;
  for (uint32_t i = 0; i < nf_ && fp == 0; ++i)
    if (fragment_[i].key == fhash) fp = fragment_[i].program;
  if (fp == 0) {
    const uint64_t bkey = binary_key("fragment", fhash);
    if (binary) fp = load_binary(bkey, true, "fragment");
    if (fp == 0) {
      const double t0 = now_ms();
      const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
      glShaderSource(fs, 1, &source, nullptr);
      glCompileShader(fs);
      GLint ok = GL_FALSE;
      glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
      if (ok != GL_TRUE) {
        char log[1024] = "";
        glGetShaderInfoLog(fs, sizeof log, nullptr, log);
        fprintf(stderr, "pica-replay: the combiner translation does not compile: %s\n", log);
      } else {
        fp = link_separate(fs, binary, "fragment");
      }
      glDeleteShader(fs);   // flagged; the program keeps its executable
      if (fp == 0) return 0x111;
      if (binary) save_binary(fp, bkey);
      if (const LinkLog log = g_link_log.load()) log("fragment", fhash, bkey, now_ms() - t0);
    }
    grow(&fragment_, nf_, &capf_);
    fragment_[nf_++] = {fhash, fp};
  }
  // The pipeline of the two, checked once: "glValidateProgramPipeline instructs the
  // implementation to validate the shader executables contained in pipeline against the current
  // GL state"
  // (https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glValidateProgramPipeline.xhtml,
  // listed in docs/reference/SOURCES.md); an interface the stages do not share fails here by
  // name instead of as an error of the draw.
  GLuint pipe = 0;
  glGenProgramPipelines(1, &pipe);
  glUseProgramStages(pipe, GL_VERTEX_SHADER_BIT, vp);
  glUseProgramStages(pipe, GL_FRAGMENT_SHADER_BIT, fp);
  glBindProgramPipeline(pipe);
  glValidateProgramPipeline(pipe);
  GLint valid = GL_FALSE;
  glGetProgramPipelineiv(pipe, GL_VALIDATE_STATUS, &valid);
  if (valid != GL_TRUE || glGetError() != GL_NO_ERROR) {
    char log[1024] = "";
    glGetProgramPipelineInfoLog(pipe, sizeof log, nullptr, log);
    fprintf(stderr, "pica-replay: the vertex and fragment programs do not make a pipeline: %s\n",
            log);
    glDeleteProgramPipelines(1, &pipe);
    return 0x111;
  }
  *program = {pipe, vp, fp, 0};
  return pica::kNumRegs;
}

uint32_t Cache::linked_pair(uint32_t vs, const char* source, uint64_t fhash,
                            vshader::Cache* vs_cache, uint64_t* queued) {
  for (uint32_t i = 0; i < np_; ++i)
    if (pairs_[i].vs == vs && pairs_[i].fhash == fhash) return pairs_[i].program;
  const bool binary = g_binary_dir[0] != '\0';
  // The binary's key: both stages' GLSL by their hashes (a vertex shader this cache's vs_cache
  // did not make has none: never saved or loaded then).
  const uint64_t vhash = vs_cache->source_hash(vs);
  uint64_t pair = fnv(0xCBF29CE484222325u, &vhash, 8);
  pair = fnv(pair, &fhash, 8);
  const uint64_t bkey = pair_binary_key(vhash, fhash);
  const bool keyed = binary && vhash != 0;
  GLuint lp = keyed ? load_binary(bkey, false, "linked") : 0;
  const PairQueue queue = g_pair_queue.load();
  if (lp == 0 && keyed && queue != nullptr) {
    // Off the render thread: queued once per pair of this cache (a pair pending already under
    // another key is not queued again), with the vertex shader's GLSL as the shader object holds
    // it (vshader::Cache gives each its source, compiled or not).
    bool pending = false;
    for (uint32_t i = 0; i < npending_ && !pending; ++i) pending = pending_[i].bkey == bkey;
    if (!pending) {
      if (const PairLog log = g_pair_log.load()) log(vhash, vs_cache->instances(vs), fhash);
      GLint length = 0;
      glGetShaderiv(vs, GL_SHADER_SOURCE_LENGTH, &length);
      char* vertex = length > 0 ? static_cast<char*>(malloc(size_t(length))) : nullptr;
      if (vertex == nullptr) return 0;
      glGetShaderSource(vs, length, nullptr, vertex);
      queue(bkey, vertex, source);
      free(vertex);
    }
    *queued = bkey;
    return 0;
  }
  if (lp == 0) {
    const double t0 = now_ms();
    if (!vs_cache->ensure_compiled(vs)) return 0;
    const GLuint fs = compile_fragment(source);
    if (fs == 0) return 0;
    lp = link_pair(vs, fs, binary);
    glDeleteShader(fs);  // flagged; the program keeps its executable
    if (lp == 0) return 0;
    if (keyed) save_binary(lp, bkey);
    const double ms = now_ms() - t0;
    ++np_linked_;
    link_ms_ += ms;
    if (const LinkLog log = g_link_log.load()) log("linked", pair, bkey, ms);
  }
  grow(&pairs_, np_, &capp_);
  pairs_[np_++] = {vs, fhash, lp};
  if (const PairLog log = g_pair_log.load()) log(vhash, vs_cache->instances(vs), fhash);
  return lp;
}

void Cache::refresh(uint32_t entry) {
  uint32_t i = 0;
  while (i < npending_ && pending_[i].entry != entry) ++i;
  if (i == npending_) return;
  Pending& p = pending_[i];
  const uint32_t ready = g_pairs_ready.load(std::memory_order_acquire);
  if (ready == p.seen) return;
  p.seen = ready;
  GLuint lp = 0;
  for (uint32_t k = 0; k < np_ && lp == 0; ++k)
    if (pairs_[k].vs == p.vs && pairs_[k].fhash == p.fhash) lp = pairs_[k].program;
  if (lp == 0) {
    lp = load_binary(p.bkey, false, "linked late");
    if (lp == 0) return;  // not saved yet, or refused: the separable pipeline stays
    grow(&pairs_, np_, &capp_);
    pairs_[np_++] = {p.vs, p.fhash, lp};
    ++np_loaded_late_;
  }
  // The separable pipeline is kept, not deleted, until the cache is: a caller may hold its name,
  // and a deleted name could come back as another pipeline's.
  grow(&retired_, nretired_, &capretired_);
  retired_[nretired_++] = entries_[entry].program.pipeline;
  entries_[entry].program = {0, 0, 0, lp};
  pending_[i] = pending_[--npending_];
}

uint32_t preload(const uint64_t* keys, uint32_t n, bool (*room)()) {
  preload_drop();
  if (g_binary_dir[0] == '\0' || n == 0) return 0;
  g_preloaded = static_cast<Preloaded*>(malloc(sizeof(Preloaded) * n));
  if (g_preloaded == nullptr) return 0;
  for (uint32_t i = 0; i < n; ++i) {
    bool twice = false;
    for (uint32_t k = 0; k < g_npreloaded && !twice; ++k) twice = g_preloaded[k].key == keys[i];
    if (twice) continue;
    if (room != nullptr && !room()) break;
    const GLuint p = load_binary(keys[i], false);
    if (p != 0) g_preloaded[g_npreloaded++] = {keys[i], p};
  }
  return g_npreloaded;
}

uint32_t preload_drop() {
  const uint32_t n = g_npreloaded;
  for (uint32_t i = 0; i < n; ++i) glDeleteProgram(g_preloaded[i].program);
  free(g_preloaded);
  g_preloaded = nullptr;
  g_npreloaded = 0;
  return n;
}

void set_uniforms(uint32_t program, const pica::Combiner& c) {
  glUniform4fv(glGetUniformLocation(program, "pica_const"), 6, &c.constant[0][0]);
  // Only a program whose stages read the buffer declares it (-1 otherwise, ignored).
  glUniform4fv(glGetUniformLocation(program, "pica_buffer"), 1, c.buffer_colour);
}

void set_fog_uniforms(uint32_t program, const pica::Fog& f) {
  const float colour[4] = {f.colour[0], f.colour[1], f.colour[2], f.flip ? 1.0f : 0.0f};
  glUniform4fv(glGetUniformLocation(program, "pica_fog_colour"), 1, colour);
  glUniform4fv(glGetUniformLocation(program, "pica_fog_lut"), pica::kFogEntries / 2, &f.lut[0][0]);
}

}  // namespace fshader
