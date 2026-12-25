// vkgl's pipelines before play (runtime/vkgl/pipelines.h): the list a run writes and a later one
// makes its pipelines from, so that no draw makes one; programs from binaries; a cold pipeline
// cache; a draw while its pipeline is being made; programs deleted and the process ended while the
// threads run; draws recorded before their pipeline is there (the threads held by a gate, not by
// time); and files that are damaged, foreign, of another version, out of range or hold a
// shader that no longer compiles. Each run is a process of its own (this program again with the
// phase's name): the pipelines are the process's.
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "vk.h"
#include "vkgl.h"

namespace {

int g_failed = 0;
const char* g_phase = "";
void check(bool ok, const char* what, int line) {
  if (!ok) printf("FAIL %s, line %d: %s\n", g_phase, line, what), ++g_failed;
}
#define CHECK(x) check((x), #x, __LINE__)

constexpr const char* kList = "p.list";
constexpr const char* kCache = "p.cache";

// --- the draws -----------------------------------------------------------------------------------

constexpr int kPrograms = 2, kStates = 4, kPipelines = kPrograms * kStates;

const char* const kVertex[kPrograms] = {
    "#version 300 es\n"
    "void main() {\n"
    "  vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "}\n",
    "#version 300 es\n"
    "layout(location = 0) in vec2 at;\n"
    "void main() { gl_Position = vec4(at, 0.0, 1.0); }\n"};
const char* const kFragment[kPrograms] = {
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 colour;\n"
    "void main() { colour = vec4(1.0, 1.0, 0.0, 1.0); }\n",
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 colour;\n"
    "void main() { colour = vec4(0.0, 1.0, 1.0, 1.0); }\n"};
// What each program's state leaves of a clear to (0, 0, 0.0, 0): plain, added, red masked off,
// with a depth buffer.
constexpr uint32_t kWant[kPrograms][kStates] = {
    {0xFF00FFFF, 0xFF00FFFF, 0xFF00FF00, 0xFF00FFFF},
    {0xFFFFFF00, 0xFFFFFF00, 0xFFFFFF00, 0xFFFFFF00}};

GLuint link(int which) {
  const GLuint p = glCreateProgram();
  const char* text[2] = {kVertex[which], kFragment[which]};
  const GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
  for (int i = 0; i < 2; ++i) {
    const GLuint s = glCreateShader(kind[i]);
    glShaderSource(s, 1, &text[i], nullptr);
    glCompileShader(s);
    glAttachShader(p, s);
    glDeleteShader(s);
  }
  glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  CHECK(ok == GL_TRUE);
  return p;
}

void save_binary(GLuint p, int which) {
  std::vector<uint8_t> bytes(1 << 20);
  GLsizei length = 0;
  GLenum format = 0;
  glGetProgramBinary(p, GLsizei(bytes.size()), &length, &format, bytes.data());
  char name[32];
  snprintf(name, sizeof name, "program%d.bin", which);
  FILE* f = fopen(name, "wb");
  CHECK(f != nullptr && length > 0);
  if (f == nullptr) return;
  fwrite(&format, 4, 1, f);
  fwrite(bytes.data(), 1, size_t(length), f);
  fclose(f);
}

GLuint load_binary(int which) {
  char name[32];
  snprintf(name, sizeof name, "program%d.bin", which);
  std::vector<uint8_t> bytes;
  GLenum format = 0;
  if (FILE* f = fopen(name, "rb")) {
    if (fread(&format, 4, 1, f) == 1)
      for (int c; (c = fgetc(f)) != EOF;) bytes.push_back(uint8_t(c));
    fclose(f);
  }
  const GLuint p = glCreateProgram();
  glProgramBinary(p, format, bytes.data(), GLsizei(bytes.size()));
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  CHECK(ok == GL_TRUE);
  return p;
}

struct Scene {
  GLuint program[kPrograms], fbo[2], vao;
};

Scene scene(bool from_binaries) {
  Scene s;
  for (int i = 0; i < kPrograms; ++i) s.program[i] = from_binaries ? load_binary(i) : link(i);
  GLuint colour, depth, vbo;
  glGenFramebuffers(2, s.fbo);
  glGenRenderbuffers(1, &colour);
  glBindRenderbuffer(GL_RENDERBUFFER, colour);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 4, 4);
  glGenRenderbuffers(1, &depth);
  glBindRenderbuffer(GL_RENDERBUFFER, depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 4, 4);
  for (int i = 0; i < 2; ++i) {
    glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[i]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour);
    if (i == 1)
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
  }
  const float triangle[6] = {-1, -1, 3, -1, -1, 3};
  glGenVertexArrays(1, &s.vao);
  glBindVertexArray(s.vao);
  glGenBuffers(1, &vbo);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof triangle, triangle, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glViewport(0, 0, 4, 4);
  return s;
}

void draw(const Scene& s, int program, int state) {
  glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[state == 3]);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  if (state == 1) glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE);
  else glDisable(GL_BLEND);
  if (state == 2) glColorMask(GL_FALSE, GL_TRUE, GL_TRUE, GL_TRUE);
  glUseProgram(s.program[program]);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  uint32_t pixel = 0;
  glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
  if (pixel != kWant[program][state])
    printf("FAIL %s: program %d state %d gives %08x\n", g_phase, program, state, pixel), ++g_failed;
}

void draw_all(const Scene& s) {
  for (int p = 0; p < kPrograms; ++p)
    for (int st = 0; st < kStates; ++st) draw(s, p, st);
}

// --- a slow driver -------------------------------------------------------------------------------

PFN_vkCreateGraphicsPipelines g_create;
std::thread::id g_main;
std::atomic<int> g_entered{0};
unsigned g_delay_ms;

VKAPI_ATTR VkResult VKAPI_CALL slow_create(VkDevice d, VkPipelineCache c, uint32_t n,
                                           const VkGraphicsPipelineCreateInfo* ci,
                                           const VkAllocationCallbacks* a, VkPipeline* out) {
  if (std::this_thread::get_id() != g_main) {
    g_entered.fetch_add(1);
    usleep(g_delay_ms * 1000);
  }
  return g_create(d, c, n, ci, a, out);
}

// The threads that make pipelines ahead take `ms` longer for each.
void slow_threads(unsigned ms) {
  g_delay_ms = ms;
  g_main = std::this_thread::get_id();
  g_create = vkgl::vk.vkCreateGraphicsPipelines;
  vkgl::vk.vkCreateGraphicsPipelines = slow_create;
}

// Threads other than the drawing one stay in vkCreateGraphicsPipelines until the drawing thread
// makes a pipeline itself, which it does at the submit for those none has taken: so at the
// submit's first wait no thread's job can be done, whatever the machine's load.
std::atomic<bool> g_gate{false}, g_open_on_main{false};
VkResult g_thread_result = VK_SUCCESS;

VKAPI_ATTR VkResult VKAPI_CALL gated_create(VkDevice d, VkPipelineCache c, uint32_t n,
                                            const VkGraphicsPipelineCreateInfo* ci,
                                            const VkAllocationCallbacks* a, VkPipeline* out) {
  if (std::this_thread::get_id() != g_main) {
    g_entered.fetch_add(1);
    while (!g_gate.load()) usleep(1000);
    if (g_thread_result != VK_SUCCESS) return g_thread_result;
  } else if (g_open_on_main) {
    g_gate = true;
  }
  return g_create(d, c, n, ci, a, out);
}

void gate_threads() {
  g_main = std::this_thread::get_id();
  g_create = vkgl::vk.vkCreateGraphicsPipelines;
  vkgl::vk.vkCreateGraphicsPipelines = gated_create;
}

// Draws of every pipeline, each into a pixel of its own, and two pixels whose value depends on
// the order of their three draws. Nothing is read back: it is all one submission.
void late_draws(const Scene& s) {
  glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[0]);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  const auto at = [&](int pixel, int program, int state) {
    glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[state == 3]);
    glViewport(pixel % 4, pixel / 4, 1, 1);
    if (state == 1) glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE);
    else glDisable(GL_BLEND);
    glColorMask(state != 2, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(s.program[program]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  };
  // The first is made in its draw; yellow, cyan added, yellow without its red: yellow.
  at(8, 0, 0), at(8, 1, 1), at(8, 0, 2);
  // Yellow, then twice the same pipeline, asked for before it can be there: white.
  at(9, 0, 0), at(9, 1, 1), at(9, 1, 1);
  for (int p = 0; p < kPrograms; ++p)
    for (int st = 0; st < kStates; ++st) at(p * kStates + st, p, st);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDisable(GL_BLEND);
  glViewport(0, 0, 4, 4);
}

void check_late_pixels(const Scene& s) {
  uint32_t pixel[16] = {};
  glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[0]);
  glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  for (int p = 0; p < kPrograms; ++p)
    for (int st = 0; st < kStates; ++st)
      if (pixel[p * kStates + st] != kWant[p][st])
        printf("FAIL %s: pixel of program %d state %d is %08x\n", g_phase, p, st,
               pixel[p * kStates + st]),
            ++g_failed;
  CHECK(pixel[8] == 0xFF00FFFF);
  CHECK(pixel[9] == 0xFFFFFFFF);
}

// Draws with no read-back and no present after some that wait for their pipelines: the
// submission is held for those, but not past the bound (gl_framebuffer.cpp, #318). Two targets
// that share no image are drawn into two at a time, so that a pass is set aside (#308) when it is
// reached.
constexpr int kBound = 4096;  // gl_framebuffer.cpp's kOpenDraws

void bound_draws(const Scene& s) {
  GLuint colour, other;
  glGenRenderbuffers(1, &colour);
  glBindRenderbuffer(GL_RENDERBUFFER, colour);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 4, 4);
  glGenFramebuffers(1, &other);
  glBindFramebuffer(GL_FRAMEBUFFER, other);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour);
  glClear(GL_COLOR_BUFFER_BIT);
  const auto at = [&](GLuint fbo, int pixel, int program) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(pixel % 4, pixel / 4, 1, 1);
    glUseProgram(s.program[program]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  };
  glDisable(GL_BLEND);
  at(s.fbo[0], 10, 0), at(other, 10, 1);  // yellow, cyan
  const auto some = [&](int n) {
    for (int i = 0; i < n; ++i) at(i & 2 ? other : s.fbo[0], 11, 0);
  };
  some(kBound / 2);
  CHECK(vkgl::stats().submits == 0);  // held, as long as the submission is small
  some(3 * kBound);
  const vkgl::Stats& n = vkgl::stats();
  CHECK(n.submits >= 3 && n.submits <= 4);
  // Added to what was there before the submissions: both white.
  glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE);
  at(s.fbo[0], 10, 1), at(other, 10, 0);
  glDisable(GL_BLEND);
  glViewport(0, 0, 4, 4);
  for (const GLuint fbo : {s.fbo[0], other}) {
    uint32_t pixel[2] = {};
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glReadPixels(2, 2, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    CHECK(pixel[0] == 0xFFFFFFFF && pixel[1] == 0xFF00FFFF);
  }
}

// --- the runs ------------------------------------------------------------------------------------

void open_gl() {
  const EGLDisplay display =
      eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
  CHECK(eglInitialize(display, nullptr, nullptr));
  const EGLint attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLConfig config = nullptr;
  EGLint n = 0;
  CHECK(eglChooseConfig(display, attribs, &config, 1, &n) && n == 1);
  const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
  const EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
  CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
}

// The pipelines of the list, made ahead on `threads` threads and waited for.
vkgl::PipelinesAhead ahead(unsigned threads) {
  vkgl::start_pipelines(threads);
  CHECK(vkgl::wait_pipelines(60000));
  return vkgl::pipelines_ahead();
}

int phase(const std::string& name) {
  const bool cold = name == "cold";
  vkgl::set_pipeline_cache(kCache, !cold);
  // The draws' own threads have phases of their own, with a list that stays empty.
  const bool late = name.rfind("late", 0) == 0;
  vkgl::set_pipeline_list(late ? "late.list" : kList, !late);
  vkgl::set_draw_threads(late && name != "late-off" ? 3 : 0);
  open_gl();

  if (name == "first" || name == "binary-first") {
    // No list: every pipeline is made in its draw and listed.
    CHECK(ahead(3).listed == 0);
    const Scene s = scene(name == "binary-first");
    if (name == "first")
      for (int i = 0; i < kPrograms; ++i) save_binary(s.program[i], i);
    draw_all(s);
    const vkgl::PipelineTimes t = vkgl::take_pipeline_times();
    CHECK(t.made == kPipelines && t.listed == 0 && t.waits == 0);
    vkgl::save_pipeline_cache();
  } else if (name == "again" || name == "cold" || name == "binary-again") {
    const vkgl::PipelinesAhead a = ahead(3);
    CHECK(a.listed == kPipelines && a.made == kPipelines && a.failed == 0 && a.ns > 0);
    const Scene s = scene(name != "again");
    draw_all(s);
    const vkgl::PipelineTimes t = vkgl::take_pipeline_times();
    CHECK(t.made == 0 && t.waits == 0);
    CHECK(vkgl::stats().pipelines == 0);
  } else if (name == "subset") {
    // A run that draws one of them keeps the others listed.
    const Scene s = scene(true);
    draw(s, 1, 2);
    CHECK(vkgl::take_pipeline_times().made == 1);
    vkgl::save_pipeline_cache();
  } else if (name == "during") {
    // The thread is inside one pipeline: that one's draw waits for it (as for any the thread has
    // taken by then), the draws of those it has not reached make their own.
    slow_threads(500);
    const Scene s = scene(true);
    vkgl::start_pipelines(1);
    while (g_entered.load() == 0) usleep(1000);
    draw_all(s);
    const vkgl::PipelineTimes t = vkgl::take_pipeline_times();
    CHECK(t.waits >= 1 && t.longest_wait_ns > 0);
    CHECK(t.made >= 1 && t.listed == t.made);
    CHECK(vkgl::wait_pipelines(60000));
    const vkgl::PipelinesAhead a = vkgl::pipelines_ahead();
    // None made twice.
    CHECK(a.made + t.made == kPipelines && a.made == uint32_t(g_entered.load()) + 1);
  } else if (name == "delete") {
    // Programs deleted while the threads work, and linked again: the pipelines are kept.
    slow_threads(30);
    Scene s = scene(true);
    vkgl::start_pipelines(2);
    draw(s, 0, 0);
    draw(s, 1, 1);
    for (const GLuint p : s.program) glDeleteProgram(p);
    glUseProgram(0);
    for (int i = 0; i < kPrograms; ++i) s.program[i] = link(i);
    draw_all(s);
    CHECK(vkgl::wait_pipelines(60000));
    const vkgl::PipelinesAhead a = vkgl::pipelines_ahead();
    const vkgl::PipelineTimes t = vkgl::take_pipeline_times();
    CHECK(a.made + t.made == kPipelines);
    vkgl::take_pipeline_times();
    for (const GLuint p : s.program) glDeleteProgram(p);
    glUseProgram(0);
    for (int i = 0; i < kPrograms; ++i) s.program[i] = load_binary(i);
    draw_all(s);
    CHECK(vkgl::take_pipeline_times().made == 0);
  } else if (name == "stop") {
    slow_threads(100);
    const Scene s = scene(true);
    vkgl::start_pipelines(2);
    while (g_entered.load() == 0) usleep(1000);
    vkgl::stop_pipelines();
    CHECK(vkgl::wait_pipelines(0));
    const vkgl::PipelinesAhead a = vkgl::pipelines_ahead();
    CHECK(a.made >= 1 && a.made < kPipelines);
    draw_all(s);
    CHECK(vkgl::take_pipeline_times().made == kPipelines - a.made);
  } else if (name == "exit") {
    // The process ends while the threads work.
    slow_threads(100);
    vkgl::start_pipelines(3);
    while (g_entered.load() == 0) usleep(1000);
  } else if (name == "ignored") {
    CHECK(ahead(3).listed == 0);
    const Scene s = scene(true);
    draw_all(s);
    CHECK(vkgl::take_pipeline_times().made == kPipelines);
    vkgl::save_pipeline_cache();
  } else if (name == "late" || name == "late-delete" || name == "late-fail") {
    // The draws return while the threads are held: recorded before their pipelines are there.
    const Scene s = scene(true);
    gate_threads();
    if (name == "late-fail") g_thread_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    late_draws(s);
    CHECK(vkgl::take_pipeline_times().made == 1);
    CHECK(vkgl::stats().pipelines == kPipelines);
    if (name == "late-delete") {
      for (const GLuint p : s.program) glDeleteProgram(p);
      glUseProgram(0);
    }
    // At least one is a thread's: the drawing thread makes what none has taken at the submit.
    while (g_entered.load() == 0) usleep(1000);
    g_open_on_main = true;
    check_late_pixels(s);  // late-fail ends by name in here
    CHECK(name != "late-fail");
    const vkgl::PipelineTimes t = vkgl::take_pipeline_times();
    CHECK(t.made == kPipelines - 1 && t.held >= 1 && t.longest_held_ns > 0 && t.waits == 0);
    CHECK(vkgl::stats().pipelines == kPipelines);
  } else if (name == "late-bound") {
    const Scene s = scene(true);
    gate_threads();
    late_draws(s);
    while (g_entered.load() == 0) usleep(1000);
    g_open_on_main = true;
    bound_draws(s);
    check_late_pixels(s);
  } else if (name == "late-off" || name == "late-query") {
    // No threads, or a query counting: each is made in its draw.
    const Scene s = scene(true);
    gate_threads();
    GLuint query = 0;
    glGenQueries(1, &query);
    if (name == "late-query") {
      // The first before the query: after it a draw may be recorded early where it can be.
      draw(s, 0, 0);
      vkgl::take_pipeline_times();
      glBeginQuery(GL_ANY_SAMPLES_PASSED, query);
    }
    late_draws(s);
    if (name == "late-query") glEndQuery(GL_ANY_SAMPLES_PASSED);
    CHECK(vkgl::take_pipeline_times().made == uint64_t(kPipelines - (name == "late-query")));
    check_late_pixels(s);
    CHECK(g_entered.load() == 0);
  } else if (name == "late-exit") {
    // The process ends with draws waiting and threads at work.
    slow_threads(100);
    const Scene s = scene(true);
    late_draws(s);
    while (g_entered.load() == 0) usleep(1000);
  } else if (name == "profile") {
    // The profile instead of the threads: every measurement, nothing kept.
    vkgl::set_pipeline_profile(31);
    CHECK(ahead(3).made == 0);
    const Scene s = scene(true);
    draw_all(s);
    CHECK(vkgl::take_pipeline_times().made == kPipelines);
  } else if (name == "stale") {
    // One shader of the list does not compile: its pipelines are left to their draws.
    const vkgl::PipelinesAhead a = ahead(3);
    CHECK(a.listed == kPipelines && a.failed == kStates && a.made == kPipelines - kStates);
    const Scene s = scene(true);
    draw_all(s);
    CHECK(vkgl::take_pipeline_times().made == kStates);
  } else {
    CHECK(!"a phase of this name");
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return g_failed == 0 ? 0 : 1;
}

// --- the files -----------------------------------------------------------------------------------

std::vector<uint8_t> read_file(const char* path) {
  std::vector<uint8_t> data;
  if (FILE* f = fopen(path, "rb")) {
    for (int c; (c = fgetc(f)) != EOF;) data.push_back(uint8_t(c));
    fclose(f);
  }
  return data;
}
void write_file(const char* path, const std::vector<uint8_t>& data) {
  FILE* f = fopen(path, "wb");
  if (f == nullptr) return;
  fwrite(data.data(), 1, data.size(), f);
  fclose(f);
}

// The list's last 8 bytes: the FNV-1a of the rest (gl_pipelines.cpp).
std::vector<uint8_t> sealed(std::vector<uint8_t> d) {
  uint64_t h = 0xCBF29CE484222325u;
  for (size_t i = 0; i + 8 < d.size(); ++i) h = (h ^ d[i]) * 0x100000001B3u;
  memcpy(d.data() + d.size() - 8, &h, 8);
  return d;
}

// This program again for `name`, which must exit with `want`; its stderr into `name`.err.
void run_to(const char* name, int want) {
  const pid_t child = fork();
  if (child == 0) {
    char err[64];
    snprintf(err, sizeof err, "%s.err", name);
    if (freopen(err, "w", stderr) == nullptr) _exit(9);
    execl("/proc/self/exe", "g_pipelines", name, static_cast<char*>(nullptr));
    _exit(9);
  }
  int status = 0;
  waitpid(child, &status, 0);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != want) {
    printf("FAIL the run %s ended with status 0x%x\n", name, status);
    const std::vector<uint8_t> e = read_file((std::string(name) + ".err").c_str());
    fwrite(e.data(), 1, e.size(), stdout);
    ++g_failed;
  }
  fflush(stdout);
}

void run(const char* name) { run_to(name, 0); }

bool said(const char* name, const char* what) {
  const std::vector<uint8_t> e = read_file((std::string(name) + ".err").c_str());
  return std::string(e.begin(), e.end()).find(what) != std::string::npos;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && strchr(argv[1], '/') == nullptr && strlen(argv[1]) < 16) {
    g_phase = argv[1];
    return phase(argv[1]);
  }
  unsetenv("VKGL_PIPELINE_CACHE");
  unsetenv("VKGL_PIPELINE_LIST");
  remove(kList);
  remove(kCache);

  run("first");
  const std::vector<uint8_t> good = read_file(kList);
  CHECK(good.size() > 40);
  run("again");
  remove(kCache);
  run("cold");
  run("subset");
  run("again");
  run("during");
  run("delete");
  run("stop");
  run("exit");
  run("profile");
  CHECK(said("profile", "vkgl: profile done") && said("profile", "profile 7 split: "));
  run("again");
  run("late");
  run("late-delete");
  run("late-bound");
  run("late-off");
  run("late-query");
  run("late-exit");
  run_to("late-fail", 3);
  CHECK(said("late-fail", "vkgl: STOP vkCreateGraphicsPipelines"));
  // The list of a run whose programs all came from binaries.
  remove(kList);
  run("binary-first");
  run("binary-again");

  const std::vector<uint8_t> list = read_file(kList);
  struct Bad {
    const char* why;
    std::vector<uint8_t> data;
  };
  std::vector<Bad> bad;
  bad.push_back({"it is too short", {1, 2, 3}});
  bad.push_back({"it is not a pipeline list", std::vector<uint8_t>(400, 0x5A)});
  std::vector<uint8_t> d = list;
  d[d.size() / 2] ^= 1;
  bad.push_back({"its checksum is wrong", d});
  d = list;
  d.resize(d.size() - 40);
  bad.push_back({"its checksum is wrong", d});
  bad.push_back({"it is cut short", sealed(d)});
  d = list;
  d[8] += 1;  // the version
  bad.push_back({"it is of another version", sealed(d)});
  d = list;
  d[12] ^= 0x40;  // the vendor
  bad.push_back({"it is of another device", sealed(d)});
  d = list;
  d[d.size() - 8 - 28 + 16] = 250;  // the last entry's first colour format
  bad.push_back({"an entry is out of range", sealed(d)});
  d = list;
  d[d.size() - 8 - 40] = 200;  // its vertex shader
  bad.push_back({"an entry is out of range", sealed(d)});
  for (const Bad& b : bad) {
    write_file(kList, b.data);
    run("ignored");
    check(said("ignored", "is ignored: ") && said("ignored", b.why), b.why, __LINE__);
    // The run wrote a good one over it.
    run("again");
  }
  // "yellow" shader of program 0 broken: the first fragment shader's text.
  d = read_file(kList);
  const char* const needle = "vec4(1.0, 1.0, 0.0, 1.0)";
  const std::string text(d.begin(), d.end());
  const size_t at = text.find(needle);
  CHECK(at != std::string::npos);
  if (at != std::string::npos) {
    d[at] = 'x';
    write_file(kList, sealed(d));
    run("stale");
  }

  if (g_failed == 0) printf("PASS pipelines\n");
  return g_failed == 0 ? 0 : 1;
}
