// The links before play without the platform (app/jni/shader_link.cpp), on the host:
// shader_link::prepare with a stand-in EGL (this file: configs with or without pbuffers,
// contexts and surfaces counted), glGetString, fshader::prelink and vshader's instanced variant,
// and the real program list (shaderlist.cpp) over a synthetic RomFS written here byte by byte
// (no game data: one SHBIN, laid out as tests/pica/t_shaderlist.cpp writes it, and one .cmb
// model with one material).
//
// What it pins: a display with pbuffer configs (no_surface false) keeps a pbuffer config
// required, a 16x16 pbuffer per context, every context and surface destroyed; a display without
// one (no_surface true) makes its contexts current on no surface; the stamp only for a whole
// list whose every job linked (a list with an undecoded material, a failed link, a stop: none,
// and the next start links again); jobs 0 and 1 the vertex program and its instanced variant,
// each job once; an absent or stale seen table makes every instanced pair; the outcome's log
// line; the key files' contents; and preload_keys.h's reading, writing and room checks.
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "fshader.h"
#include "preload_keys.h"
#include "shader_link.h"
#include "shader_prep.h"
#include "vsh_test.h"
#include "vshader.h"

namespace {

// --- the stand-ins ------------------------------------------------------------------------------
std::mutex g_mu;
int g_display_tag;
bool g_pbuffer_configs = true;     // the display offers a pbuffer config
std::atomic<int> g_contexts{0}, g_surfaces{0}, g_pbuffers_made{0}, g_current_no_surface{0};
std::atomic<int> g_made_current{0}, g_misuse{0};
std::atomic<int> g_pair_links{0};
std::vector<std::string> g_pairs;  // under g_mu: each pair linked, "<P|I>:<fragment text>"
std::atomic<int> g_prelinks{0}, g_fail_job_text{0};  // fail the prelink of a text holding "FAILME"
std::vector<std::string> g_texts;  // under g_mu: each prelinked text, with its kind
std::vector<std::string> g_log;    // under g_mu
std::string g_binary_dir;
thread_local EGLContext t_current = EGL_NO_CONTEXT;

EGLDisplay fake_display() { return &g_display_tag; }
EGLContext fake_context(EGLDisplay d, EGLConfig, EGLContext) {
  if (d != &g_display_tag) g_misuse.fetch_add(1);
  g_contexts.fetch_add(1);
  return reinterpret_cast<EGLContext>(new int(0));
}

}  // namespace

void app_log(const char* fmt, ...) {
  char line[2048];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  std::lock_guard<std::mutex> l(g_mu);
  g_log.push_back(line);
}

extern "C" {
EGLBoolean eglInitialize(EGLDisplay d, EGLint*, EGLint*) { return d == &g_display_tag; }
EGLint eglGetError() { return EGL_SUCCESS; }
EGLBoolean eglChooseConfig(EGLDisplay, const EGLint* a, EGLConfig* c, EGLint n, EGLint* got) {
  bool wants_pbuffer = false;
  for (int i = 0; a[i] != EGL_NONE; i += 2)
    if (a[i] == EGL_SURFACE_TYPE && (a[i + 1] & EGL_PBUFFER_BIT)) wants_pbuffer = true;
  *got = wants_pbuffer && !g_pbuffer_configs ? 0 : 1;
  if (*got && n > 0) *c = reinterpret_cast<EGLConfig>(&g_display_tag);
  return EGL_TRUE;
}
EGLSurface eglCreatePbufferSurface(EGLDisplay, EGLConfig, const EGLint* a) {
  if (!g_pbuffer_configs) g_misuse.fetch_add(1);
  EGLint w = 0, h = 0;
  for (int i = 0; a[i] != EGL_NONE; i += 2) {
    if (a[i] == EGL_WIDTH) w = a[i + 1];
    if (a[i] == EGL_HEIGHT) h = a[i + 1];
  }
  if (w != 16 || h != 16) g_misuse.fetch_add(1);
  g_surfaces.fetch_add(1), g_pbuffers_made.fetch_add(1);
  return reinterpret_cast<EGLSurface>(new int(1));
}
EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface draw, EGLSurface read, EGLContext ctx) {
  if (draw != read) g_misuse.fetch_add(1);
  if (ctx != EGL_NO_CONTEXT) {
    g_made_current.fetch_add(1);
    if (draw == EGL_NO_SURFACE) g_current_no_surface.fetch_add(1);
  }
  t_current = ctx;
  return EGL_TRUE;
}
EGLBoolean eglDestroyContext(EGLDisplay, EGLContext c) {
  delete static_cast<int*>(static_cast<void*>(c));
  g_contexts.fetch_sub(1);
  return EGL_TRUE;
}
EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface s) {
  delete static_cast<int*>(static_cast<void*>(s));
  g_surfaces.fetch_sub(1);
  return EGL_TRUE;
}
EGLBoolean eglReleaseThread() {
  t_current = EGL_NO_CONTEXT;
  return EGL_TRUE;
}
const GLubyte* glGetString(GLenum name) {
  if (t_current == EGL_NO_CONTEXT) return nullptr;
  if (name == GL_RENDERER) return reinterpret_cast<const GLubyte*>("Fake GPU");
  if (name == GL_VERSION) return reinterpret_cast<const GLubyte*>("OpenGL ES 3.2 fake");
  return nullptr;
}
}  // extern "C"

namespace fshader {
void set_binary_dir(const char* dir) { g_binary_dir = dir; }
// Whether the cache holds the file of `key`, as fshader.cpp names it: then the program is cached.
static bool on_disk(uint64_t key) {
  char name[32];
  snprintf(name, sizeof name, "/%016llx.bin", (unsigned long long)key);
  return access((g_binary_dir + name).c_str(), F_OK) == 0;
}
Prelinked prelink(bool vertex, const char* source) {
  if (t_current == EGL_NO_CONTEXT) g_misuse.fetch_add(1);
  g_prelinks.fetch_add(1);
  {
    std::lock_guard<std::mutex> l(g_mu);
    g_texts.push_back(std::string(vertex ? "V:" : "F:") + source);
  }
  if (g_fail_job_text.load() && strstr(source, "INSTANCED") != nullptr) return Prelinked::kFailed;
  return on_disk(prelink_key(vertex, source)) ? Prelinked::kCached : Prelinked::kLinked;
}
// The fake's keys: the vertex program 0x1111, its instanced variant 0x2222, a fragment program
// 0x3000 and its text's length.
uint64_t prelink_key(bool vertex, const char* source) {
  if (!vertex) return 0x3000 + strlen(source);
  return strstr(source, "INSTANCED") != nullptr ? 0x2222 : 0x1111;
}
// A pair's key: its vertex program's key in the high half, its fragment program's in the low.
uint64_t prelink_pair_key(const char* vertex, const char* fragment) {
  return prelink_key(true, vertex) << 32 | prelink_key(false, fragment);
}
Prelinked prelink_pair(uint64_t key, const char* vertex, const char* fragment) {
  if (t_current == EGL_NO_CONTEXT || key != prelink_pair_key(vertex, fragment)) g_misuse.fetch_add(1);
  g_pair_links.fetch_add(1);
  std::lock_guard<std::mutex> l(g_mu);
  g_pairs.push_back(std::string(key >> 32 == 0x2222 ? "I:" : "P:") + fragment);
  return on_disk(key) ? Prelinked::kCached : Prelinked::kLinked;
}
}  // namespace fshader
namespace vshader {
uint32_t instance_slots(uint32_t* align) {
  if (align != nullptr) *align = 1;
  return t_current != EGL_NO_CONTEXT ? 2 : 0;
}
char* instanced_source(const char* source, uint32_t) {
  const size_t n = strlen(source);
  char* s = static_cast<char*>(malloc(n + 16));
  memcpy(s, "//INSTANCED\n", 12);
  memcpy(s + 12, source, n + 1);
  return s;
}
}  // namespace vshader

namespace {

using Bytes = std::vector<uint8_t>;
void p8(Bytes& b, size_t at, uint32_t v) {
  if (b.size() < at + 1) b.resize(at + 1);
  b[at] = uint8_t(v);
}
void p16(Bytes& b, size_t at, uint32_t v) { p8(b, at, v), p8(b, at + 1, v >> 8); }
void p32(Bytes& b, size_t at, uint32_t v) { p16(b, at, v), p16(b, at + 2, v >> 16); }
void pf(Bytes& b, size_t at, float f) {
  uint32_t v;
  memcpy(&v, &f, 4);
  p32(b, at, v);
}
void pad4(Bytes& b) { b.resize((b.size() + 3) & ~size_t(3)); }

// The SHBIN of tests/pica/t_shaderlist.cpp: MOV o0-o2 from v0-v2, END.
Bytes shbin() {
  Bytes b(0x10, 0);
  memcpy(b.data(), "DVLB", 4);
  p32(b, 4, 1);
  const size_t dvlp = 0xC;
  b.resize(dvlp + 0x28);
  memcpy(b.data() + dvlp, "DVLP", 4);
  const uint32_t code[] = {vt::f1(vt::kMov, vt::o(0), vt::v(0), 0, 0),
                           vt::f1(vt::kMov, vt::o(1), vt::v(1), 0, 0),
                           vt::f1(vt::kMov, vt::o(2), vt::v(2), 0, 0), vt::kEnd};
  p32(b, dvlp + 0x8, 0x28), p32(b, dvlp + 0xC, 4);
  for (int i = 0; i < 4; ++i) p32(b, dvlp + 0x28 + 4 * i, code[i]);
  p32(b, dvlp + 0x10, 0x38), p32(b, dvlp + 0x14, 1);
  p32(b, dvlp + 0x38, vt::desc(vt::kAll)), p32(b, dvlp + 0x3C, 0xF);
  const size_t e = dvlp + 0x40;
  p32(b, 8, uint32_t(e));
  b.resize(e + 0x40);
  memcpy(b.data() + e, "DVLE", 4);
  p8(b, e + 6, 0);
  p32(b, e + 0x8, 0), p32(b, e + 0xC, 3);
  p32(b, e + 0x28, 0x40), p32(b, e + 0x2C, 4);
  const uint16_t outs[4][4] = {{0, 0, 0xF, 0}, {2, 1, 0xF, 0}, {3, 2, 0x3, 0}, {4, 2, 0x4, 0}};
  for (int i = 0; i < 4; ++i)
    for (int k = 0; k < 4; ++k) p16(b, e + 0x40 + 8 * i + 2 * k, outs[i][k]);
  return b;
}

// A combiner record (0x28 bytes) as shaderlist.cpp's stage_words() decodes it, and a material
// (0x15C bytes) as material_words() does: the lighting byte, stages and record indices, the alpha
// test, the blend byte and its record.
struct Rec {
  uint16_t rgb, alpha, buf_rgb, buf_alpha, src[3], src_a[3];
};
void rec(Bytes& b, size_t at, const Rec& r) {
  p16(b, at, r.rgb), p16(b, at + 2, r.alpha), p16(b, at + 4, 1), p16(b, at + 6, 1);
  p16(b, at + 8, r.buf_rgb), p16(b, at + 0xA, r.buf_alpha);
  for (int j = 0; j < 3; ++j) {
    p16(b, at + 0xC + 2 * j, r.src[j]);
    p16(b, at + 0x12 + 2 * j, 0x300);    // source colour
    p16(b, at + 0x18 + 2 * j, r.src_a[j]);
    p16(b, at + 0x1E + 2 * j, 0x302);    // source alpha
  }
}
constexpr uint16_t kReplace = 0x1E01, kModulate = 0x2100, kPrimary = 0x8577, kFragPrimary = 0x6210,
                   kTex0 = 0x84C0, kPrevious = 0x8578, kNoBuf = 0x8579;
const std::vector<Rec> kRecs = {
    {kModulate, kReplace, kNoBuf, kNoBuf, {kPrimary, kTex0, kPrimary}, {kTex0, kPrimary, kPrimary}},
    {kModulate, kReplace, kNoBuf, kNoBuf, {kFragPrimary, kTex0, kPrimary}, {kTex0, kPrimary, kPrimary}},
    {kReplace, kReplace, kPrevious, kNoBuf, {kPrevious, kPrimary, kPrimary}, {kPrevious, kPrimary, kPrimary}},
    {0x1234, kReplace, kNoBuf, kNoBuf, {kPrimary, kPrimary, kPrimary}, {kPrimary, kPrimary, kPrimary}},
};
struct Mat {
  uint8_t lit;
  int32_t stages;
  int16_t idx[6];
  int8_t alpha_on;
  uint8_t ref;
  uint16_t func;
  uint8_t blend;
};
void mat(Bytes& b, size_t at, const Mat& m) {
  p8(b, at, m.lit);
  p32(b, at + 0x120, uint32_t(m.stages));
  for (int s = 0; s < 6; ++s) p16(b, at + 0x124 + 2 * s, uint16_t(m.idx[s]));
  p8(b, at + 0x130, uint8_t(m.alpha_on)), p8(b, at + 0x131, m.ref), p16(b, at + 0x132, m.func);
  p8(b, at + 0x138, m.blend);
  p16(b, at + 0x13C, 0x302), p16(b, at + 0x13E, 0x303), p16(b, at + 0x140, 0x8006);
  p16(b, at + 0x144, 0x1), p16(b, at + 0x146, 0x0), p16(b, at + 0x148, 0x8006);
  pf(b, at + 0x14C, 0.5f), pf(b, at + 0x150, 1.0f), pf(b, at + 0x154, 0.0f), pf(b, at + 0x158, -1.0f);
}
// M0: lighting off, one stage RGB Modulate(primary colour, texture 0), alpha Replace(texture 0);
// alpha test on, Greater (0x204), reference 0x80; blend on.
constexpr Mat kM0 = {0, 1, {0}, 1, 0x80, 0x204, 1};
// M2: its record's RGB combine mode is in no table: UNDECODED, both variants.
constexpr Mat kM2 = {0, 1, {3}, 0, 0, 0x207, 0};
Bytes model(const std::vector<Mat>& mats, const std::vector<Rec>& recs) {
  Bytes b(0x40, 0);
  memcpy(b.data(), "cmb ", 4);
  p32(b, 0x28, 0x40);
  p32(b, 0x40 + 0x8, uint32_t(mats.size()));
  for (size_t i = 0; i < mats.size(); ++i) mat(b, 0x40 + 0xC + 0x15C * i, mats[i]);
  const size_t r0 = 0x40 + 0xC + 0x15C * mats.size();
  for (size_t i = 0; i < recs.size(); ++i) rec(b, r0 + 0x28 * i, recs[i]);
  b.resize(r0 + 0x28 * recs.size());
  return b;
}

struct File {
  const char* name;
  Bytes data;
};
// A level-3 image with these files in its root directory (no subdirectories).
Bytes image(const std::vector<File>& files) {
  Bytes dm(0x18), fm, data;
  p32(dm, 0x0, 0), p32(dm, 0x4, ~0u), p32(dm, 0x8, ~0u), p32(dm, 0xC, ~0u), p32(dm, 0x10, ~0u);
  p32(dm, 0x14, 0);
  uint32_t last = ~0u;
  for (const File& f : files) {
    const size_t at = fm.size();
    Bytes n;
    for (const char* s = f.name; *s; ++s) n.push_back(uint8_t(*s)), n.push_back(0);
    while (data.size() % 16) data.push_back(0);
    fm.resize(at + 0x20);
    p32(fm, at, 0), p32(fm, at + 0x4, ~0u), p32(fm, at + 0x8, uint32_t(data.size()));
    p32(fm, at + 0xC, 0), p32(fm, at + 0x10, uint32_t(f.data.size())), p32(fm, at + 0x14, 0);
    p32(fm, at + 0x18, ~0u), p32(fm, at + 0x1C, uint32_t(n.size()));
    fm.insert(fm.end(), n.begin(), n.end());
    pad4(fm);
    if (last == ~0u) p32(dm, 0xC, uint32_t(at));
    else p32(fm, last + 0x4, uint32_t(at));
    last = uint32_t(at);
    data.insert(data.end(), f.data.begin(), f.data.end());
  }
  Bytes b(0x28, 0);
  const uint32_t dmo = 0x28, fmo = uint32_t(dmo + dm.size());
  uint32_t datao = uint32_t(fmo + fm.size());
  datao = (datao + 15) & ~15u;
  p32(b, 0, 0x28), p32(b, 0xC, dmo), p32(b, 0x10, uint32_t(dm.size()));
  p32(b, 0x1C, fmo), p32(b, 0x20, uint32_t(fm.size())), p32(b, 0x24, datao);
  b.insert(b.end(), dm.begin(), dm.end());
  b.insert(b.end(), fm.begin(), fm.end());
  b.resize(datao);
  b.insert(b.end(), data.begin(), data.end());
  return b;
}

void put(const std::string& path, const Bytes& b) {
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  CHECK(fd >= 0 && write(fd, b.data(), b.size()) == ssize_t(b.size()));
  close(fd);
}

bool exists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

void reset() {
  std::lock_guard<std::mutex> l(g_mu);
  g_texts.clear(), g_log.clear(), g_pairs.clear();
  g_pair_links.store(0);
  g_prelinks.store(0), g_made_current.store(0), g_current_no_surface.store(0);
  g_pbuffers_made.store(0);
}

bool logged(const char* what) {
  std::lock_guard<std::mutex> l(g_mu);
  for (const std::string& s : g_log)
    if (s.find(what) != std::string::npos) return true;
  return false;
}

EGLContext context32(EGLDisplay d, EGLConfig c, EGLContext s) { return fake_context(d, c, s); }

shader_prep::Outcome run(const std::string& files, const std::string& romfs, bool no_surface,
                         int64_t version, const shader_prep::Stop* stop = nullptr,
                         bool pairs = false, const std::vector<uint64_t>* seen = nullptr,
                         const char* vertex_path = "/v.shbin") {
  reset();
  shader_prep::Progress p;
  shader_link::Args a = {};
  a.files = files.c_str();
  a.romfs = romfs.c_str();
  a.vertex_path = vertex_path;
  a.version_code = version;
  a.egl = {fake_display, context32, no_surface ? "GLES 3" : "GLES 3.2", no_surface};
  a.pairs = pairs;
  if (seen != nullptr) a.seen = seen->data(), a.nseen = uint32_t(seen->size());
  const shader_prep::Outcome o = shader_link::prepare(a, &p, stop);
  CHECK(p.phase.load() == shader_prep::kDone);
  // Lifetimes: every context and surface the links made is gone, whatever the outcome.
  CHECK(g_contexts.load() == 0 && g_surfaces.load() == 0 && g_misuse.load() == 0);
  return o;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string root = argc > 1 ? argv[1] : "/tmp/t_shader_link";
  const std::string files = root + "/files";
  mkdir(root.c_str(), 0700);
  mkdir(files.c_str(), 0700);
  const Bytes lead(0x123, 0xAA), img = image({{"v.shbin", shbin()},
                                               {"m.cmb", model({kM0}, kRecs)}});
  {
    const int fd = open((root + "/rom.bin").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && write(fd, lead.data(), lead.size()) == ssize_t(lead.size()) &&
          write(fd, img.data(), img.size()) == ssize_t(img.size()));
    close(fd);
  }
  char spec[512];
  snprintf(spec, sizeof spec, "%s/rom.bin:0x%zx:%zu", root.c_str(), lead.size(), img.size());
  const std::string stamp = files + "/shader-cache/list.stamp";
  unlink(stamp.c_str());

  // 1. A display with pbuffer configs and no_surface false: the whole list (the vertex program,
  //    its instanced variant and the material's fragment programs) linked once each, on 16x16
  //    pbuffers, stamped with the versionCode.
  g_pbuffer_configs = true;
  shader_prep::Outcome o = run(files, spec, false, 42);
  if (o.result != shader_prep::kComplete) {
    std::lock_guard<std::mutex> l(g_mu);
    for (const std::string& s : g_log) printf("log: %s\n", s.c_str());
    printf("outcome %s: %s\n", shader_prep::result_name(o.result), o.why);
  }
  CHECK(o.result == shader_prep::kComplete && o.jobs > 2 && o.ran == o.jobs && o.failed == 0);
  const uint32_t n = o.jobs;
  {
    // Every program of the list is a job, beside the two vertex programs.
    unsigned listed = 0;
    std::lock_guard<std::mutex> l(g_mu);
    for (const std::string& t : g_log) {
      unsigned v = 0, mats = 0;
      if (sscanf(t.c_str(), "shader list: %u programs from %u materials", &v, &mats) == 2)
        listed = v;
    }
    CHECK(listed > 0 && n == listed + 2);
  }
  CHECK(g_prelinks.load() == int(n));
  CHECK(g_pbuffers_made.load() >= 2 && g_current_no_surface.load() == 0);
  {
    std::lock_guard<std::mutex> l(g_mu);
    uint32_t v = 0, inst = 0, f = 0;
    for (const std::string& t : g_texts) {
      if (t.rfind("F:", 0) == 0) ++f;
      else if (t.find("INSTANCED") != std::string::npos) ++inst;
      else ++v;
    }
    CHECK(v == 1 && inst == 1 && f == n - 2);  // jobs 0 and 1 the vertex programs, the rest fragments
  }
  CHECK(g_binary_dir == files + "/shader-cache");
  CHECK(exists(stamp));
  {
    char buf[512] = "";
    const int fd = open(stamp.c_str(), O_RDONLY);
    CHECK(fd >= 0 && read(fd, buf, sizeof buf - 1) > 0);
    close(fd);
    char want[256];
    snprintf(want, sizeof want, "shader-list 2\nversionCode 42\nGL_RENDERER Fake GPU\nGL_VERSION "
                                "OpenGL ES 3.2 fake\nprograms %u\n", n);
    CHECK(strcmp(buf, want) == 0);
  }
  {
    char want[160];
    snprintf(want, sizeof want, "%u programs, %u linked, 0 already saved, 0 failed, 0 not reached; "
                                "stamp written", n, n);
    CHECK(logged("shaders: first start complete in ") && logged(want));
  }
  {
    // The key files a first start leaves for the draws ahead: both vertex programs, and at
    // least one fragment program to draw them with.
    char buf[256] = "";
    int fd = open((files + "/shader-cache/vertex.keys").c_str(), O_RDONLY);
    CHECK(fd >= 0 && read(fd, buf, sizeof buf - 1) == 34);
    close(fd);
    CHECK(strstr(buf, "0000000000001111\n") != nullptr &&
          strstr(buf, "0000000000002222\n") != nullptr);
    memset(buf, 0, sizeof buf);
    fd = open((files + "/shader-cache/fragment.keys").c_str(), O_RDONLY);
    const ssize_t got = fd >= 0 ? read(fd, buf, sizeof buf - 1) : 0;
    close(fd);
    CHECK(got >= 17 && got <= 4 * 17 && got % 17 == 0 && strncmp(buf, "0000000000003", 13) == 0);
  }
  // 2. The same again: current, nothing linked; another versionCode: linked again.
  o = run(files, spec, false, 42);
  CHECK(o.result == shader_prep::kCurrent && g_prelinks.load() == 0);
  CHECK(logged("shaders: current for versionCode 42, Fake GPU, OpenGL ES 3.2 fake: nothing linked"));
  o = run(files, spec, false, 43);
  CHECK(o.result == shader_prep::kComplete && g_prelinks.load() == int(n));

  // 2b. With the linked pairs: after the list's programs each fragment program's pair with the
  //     vertex program, then each one's with the instanced variant, every pair once, under the
  //     key a draw looks it up by; without them (above) no pair at all. No seen table is given,
  //     so the list is unknown and every instanced pair is made, and the log says so.
  CHECK(g_pair_links.load() == 0);
  o = run(files, spec, false, 44, nullptr, true);
  CHECK(o.result == shader_prep::kComplete && o.failed == 0);
  CHECK(o.jobs == 3 * (n - 2) + 2 && o.ran == o.jobs);
  CHECK(g_prelinks.load() == int(n) && g_pair_links.load() == int(2 * (n - 2)));
  {
    std::lock_guard<std::mutex> l(g_mu);
    std::vector<std::string> plain, inst, fragments;
    for (const std::string& t : g_pairs) (t[0] == 'P' ? plain : inst).push_back(t.substr(2));
    for (const std::string& t : g_texts)
      if (t.rfind("F:", 0) == 0) fragments.push_back(t.substr(2));
    std::sort(plain.begin(), plain.end()), std::sort(inst.begin(), inst.end());
    std::sort(fragments.begin(), fragments.end());
    CHECK(plain == fragments && inst == fragments);
    CHECK(std::adjacent_find(fragments.begin(), fragments.end()) == fragments.end());
  }
  {
    char want[120];
    snprintf(want, sizeof want, "shaders: of them %u linked pairs made and 0 already saved",
             2 * (n - 2));
    CHECK(logged(want));
  }
  CHECK(logged("programs seen instanced are not in it: every instanced pair is linked"));
  CHECK(logged("0 of the 0 programs seen instanced"));

  // 2c. With a table the list holds: every plain pair, and the instanced pairs of the table's
  //     programs alone; with one name more that the list does not hold, every one again.
  {
    std::vector<std::string> fragments;
    {
      std::lock_guard<std::mutex> l(g_mu);
      for (const std::string& t : g_texts)
        if (t.rfind("F:", 0) == 0) fragments.push_back(t.substr(2));
    }
    std::sort(fragments.begin(), fragments.end());
    uint64_t h = 0xCBF29CE484222325u;
    for (const char ch : fragments.back()) h = (h ^ uint8_t(ch)) * 0x100000001B3u;
    std::vector<uint64_t> seen = {h};
    o = run(files, spec, false, 45, nullptr, true, &seen);
    CHECK(o.result == shader_prep::kComplete && o.failed == 0);
    CHECK(o.jobs == 2 * (n - 2) + 1 + 2 && o.ran == o.jobs && g_pair_links.load() == int(n - 1));
    CHECK(!logged("every instanced pair is linked"));
    std::vector<std::string> plain, inst;
    {
      std::lock_guard<std::mutex> l(g_mu);
      for (const std::string& t : g_pairs) (t[0] == 'P' ? plain : inst).push_back(t.substr(2));
    }
    std::sort(plain.begin(), plain.end());
    CHECK(plain == fragments && inst.size() == 1 && inst[0] == fragments.back());
    seen.push_back(h ^ 1);
    o = run(files, spec, false, 46, nullptr, true, &seen);
    CHECK(o.jobs == 3 * (n - 2) + 2 && logged("1 of the 2 programs seen instanced are not in it"));
  }

  // 3. A display without pbuffer configs and no_surface false: failed by name, nothing linked;
  //    the old stamp gone is not needed (the driver comes first), but no new one is written.
  g_pbuffer_configs = false;
  unlink(stamp.c_str());
  o = run(files, spec, false, 42);
  CHECK(o.result == shader_prep::kFailed && strstr(o.why, "no GLES 3 pbuffer config") != nullptr);
  CHECK(g_prelinks.load() == 0 && !exists(stamp) && g_made_current.load() == 0);

  // 4. no_surface true on the same display: every context current on no surface, no pbuffer
  //    made, the whole list linked and stamped.
  o = run(files, spec, true, 7);
  CHECK(o.result == shader_prep::kComplete && g_prelinks.load() == int(n));
  CHECK(g_pbuffers_made.load() == 0 && g_current_no_surface.load() >= 2);
  CHECK(exists(stamp));
  // ... and with pbuffer configs offered, it takes the pbuffers.
  g_pbuffer_configs = true;
  o = run(files, spec, true, 8);
  CHECK(o.result == shader_prep::kComplete && g_pbuffers_made.load() >= 2 &&
        g_current_no_surface.load() == 0);

  // 5. A RomFS whose material does not decode: the list is not whole - linked, not stamped, and
  //    the old stamp removed, so the next start links again.
  {
    const Bytes bad = image({{"v.shbin", shbin()},
                             {"bad.cmb", model({kM2}, kRecs)}});
    put(root + "/bad.bin", bad);
    const std::string bad_spec = root + "/bad.bin:0:" + std::to_string(bad.size());
    o = run(files, bad_spec, true, 9);
    CHECK(o.result == shader_prep::kIncomplete && o.undecoded >= 1 && g_prelinks.load() == int(o.jobs) && o.jobs >= 2);
    CHECK(!exists(stamp));
    CHECK(logged("the list is not whole, it is linked but not stamped"));
  }
  o = run(files, spec, true, 9);
  CHECK(o.result == shader_prep::kComplete && exists(stamp));

  // 6. A link that fails: incomplete, no stamp; the next start links again.
  g_fail_job_text.store(1);
  o = run(files, spec, true, 10);
  CHECK(o.result == shader_prep::kIncomplete && o.failed == 1 && !exists(stamp));
  CHECK(logged("shaders: FAIL the instanced vertex program"));
  g_fail_job_text.store(0);
  o = run(files, spec, true, 10);
  CHECK(o.result == shader_prep::kComplete && g_prelinks.load() == int(n) && exists(stamp));

  // 7. Refused RomFS specs: missing file, zero size, no spec fields or too long; and a missing or
  //    absent vertex path: failed, nothing linked, no stamp.
  {
    const std::string refused_specs[] = {
        root + "/missing.bin:0x0:0x100", root + "/rom.bin:0x0:0", "nospec",
        std::string(1300, 'x'),
    };
    for (const std::string& bad : refused_specs) {
      o = run(files, bad, true, 11);
      CHECK(o.result == shader_prep::kFailed && g_prelinks.load() == 0 && !exists(stamp));
    }
    o = run(files, spec, true, 11, nullptr, false, nullptr, nullptr);
    CHECK(o.result == shader_prep::kFailed &&
          strstr(o.why, "no vertex program path") != nullptr && g_prelinks.load() == 0 &&
          !exists(stamp));
    o = run(files, spec, true, 11, nullptr, false, nullptr, "/missing.shbin");
    CHECK(o.result == shader_prep::kFailed &&
          strstr(o.why, "no /missing.shbin") != nullptr && g_prelinks.load() == 0 &&
          !exists(stamp));
  }

  // 8. A stop asked before the start: stopped, no stamp.
  shader_prep::Stops stops;
  stops.ask(1);
  const shader_prep::Stop stop{&stops, 1};
  o = run(files, spec, true, 12, &stop);
  CHECK(o.result == shader_prep::kStopped && g_prelinks.load() == 0 && !exists(stamp));

  // 9. preload_keys.h: MemAvailable and room, the key file's read/write form (0600, 16 hex
  //    digits a line, atomic rename), duplicate and malformed lines, and the cap.
  {
    auto bytes_of = [](const std::string& s) { return Bytes(s.begin(), s.end()); };
    const std::string meminfo = root + "/meminfo";
    uint64_t kb = 0;
    put(meminfo, bytes_of("MemTotal: 1000 kB\nMemAvailable: 409600 kB\n"));
    CHECK(preload_mem_available_kb(meminfo.c_str(), &kb) && kb == 409600u);
    CHECK(preload_room(meminfo.c_str(), 400, &kb) && kb == 409600u);
    CHECK(!preload_room(meminfo.c_str(), 401, &kb) && kb == 409600u);
    put(meminfo, bytes_of("MemTotal: 1000 kB\n"));
    CHECK(!preload_mem_available_kb(meminfo.c_str(), &kb));
    CHECK(!preload_room(meminfo.c_str(), 1, &kb) && kb == 0);
    CHECK(!preload_room((root + "/no-meminfo").c_str(), 1, &kb) && kb == 0);

    const std::string keys_path = root + "/preload.keys";
    const std::string part = keys_path + ".part";
    unlink(keys_path.c_str());
    uint64_t keys[8] = {};
    CHECK(preload_keys_read(keys_path.c_str(), keys, 8) == 0);
    const uint64_t used[] = {0x22, 0x11};
    const uint64_t old[] = {0x33, 0x22, 0x44};
    CHECK(preload_keys_write(keys_path.c_str(), used, 2, old, 3));
    CHECK(!exists(part));
    struct stat st;
    CHECK(stat(keys_path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(preload_keys_read(keys_path.c_str(), keys, 8) == 4);
    CHECK(keys[0] == 0x11 && keys[1] == 0x22 && keys[2] == 0x33 && keys[3] == 0x44);
    {
      char buf[128] = "";
      const int fd = open(keys_path.c_str(), O_RDONLY);
      CHECK(fd >= 0 && read(fd, buf, sizeof buf - 1) == 68);
      close(fd);
      CHECK(strcmp(buf, "0000000000000011\n0000000000000022\n"
                        "0000000000000033\n0000000000000044\n") == 0);
    }
    put(keys_path, bytes_of("0000000000000001\nbad\n0000000000000002\n"));
    CHECK(preload_keys_read(keys_path.c_str(), keys, 8) == 1 && keys[0] == 1);
    put(keys_path, bytes_of("0000000000000001\n0000000000000001\n"
                            "0000000000000002\n"));
    CHECK(preload_keys_read(keys_path.c_str(), keys, 8) == 2 && keys[0] == 1 && keys[1] == 2);
    put(keys_path, bytes_of("0000000000000001\n0000000000000002\n0000000000000003\n"));
    CHECK(preload_keys_read(keys_path.c_str(), keys, 2) == 2 && keys[1] == 2);
    std::vector<uint64_t> many(300);
    for (size_t i = 0; i < many.size(); ++i) many[i] = 1000u + uint32_t(i);
    CHECK(preload_keys_write(keys_path.c_str(), many.data(), uint32_t(many.size()), nullptr, 0));
    uint64_t big[kPreloadKeys + 1] = {};
    CHECK(preload_keys_read(keys_path.c_str(), big, kPreloadKeys + 1) == kPreloadKeys);
    CHECK(big[0] == many.back() && big[kPreloadKeys - 1] == many[many.size() - kPreloadKeys]);
    CHECK(big[kPreloadKeys] == 0);
    CHECK(stat(keys_path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
  }

  puts("PASS shader_link");
  return 0;
}
