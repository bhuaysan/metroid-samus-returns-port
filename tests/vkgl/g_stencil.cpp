// The stencil test in vkgl's draws: a draw with GL_STENCIL_TEST enabled is never drawn as if the
// test were off. Pixels and stencil values after the compare functions, the three ops, the two
// masks and the reference on a depth and stencil buffer; a framebuffer without one passes every
// fragment; a pass that begins with a draw that leaves the depth image alone keeps the stencil for
// a later draw that tests it, and the other way round. One state for both faces: a call for one
// face stops by name, in a process of its own (this program again).
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

namespace {

#define CHECK(e)                                                      \
  do {                                                                \
    if (!(e)) {                                                       \
      printf("FAIL g_stencil.cpp:%d (%s) %s\n", __LINE__, what, #e);  \
      exit(1);                                                        \
    }                                                                 \
  } while (0)

char what[96] = "setup";

constexpr int kW = 8;  // one column per stencil value of a case
GLint at_z, at_colour;

void context() {
  EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
  CHECK(eglInitialize(d, nullptr, nullptr));
  const EGLint ca[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  const EGLContext c = eglCreateContext(d, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
  CHECK(eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c));
}

// A triangle over the whole viewport at depth `z` (-1 to 1) in colour `colour`.
void program() {
  const char* const text[2] = {
      "#version 300 es\nuniform float z;\nvoid main() {\n"
      "  gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, z, 1.0);\n"
      "}\n",
      "#version 300 es\nprecision highp float;\nuniform vec4 colour;\nout vec4 c;\n"
      "void main() { c = colour; }\n"};
  const GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
  const GLuint p = glCreateProgram();
  for (int i = 0; i < 2; ++i) {
    const GLuint s = glCreateShader(kind[i]);
    glShaderSource(s, 1, &text[i], nullptr);
    glCompileShader(s);
    glAttachShader(p, s);
  }
  glLinkProgram(p);
  glUseProgram(p);
  at_z = glGetUniformLocation(p, "z");
  at_colour = glGetUniformLocation(p, "colour");
  GLuint vao;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
}

GLuint target(bool with_depth) {
  GLuint fbo, rb[2];
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenRenderbuffers(2, rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, kW, kW);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
  if (with_depth) {
    glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, kW, kW);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
  }
  glViewport(0, 0, kW, kW);
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  return fbo;
}

void draw(float z, int colour) {
  const float c[4] = {float(colour) / 255.0f, 0, 0, 1};
  glUniform1f(at_z, z);
  glUniform4fv(at_colour, 1, c);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

// Colour 0, depth 0.5, and column x of the stencil values[x].
void fill(const int (&values)[kW]) {
  glDisable(GL_STENCIL_TEST);
  glStencilMask(0xFF);
  glDepthMask(GL_TRUE);
  glEnable(GL_SCISSOR_TEST);
  for (int x = 0; x < kW; ++x) {
    glScissor(x, 0, 1, kW);
    glClearColor(0, 0, 0, 1);
    glClearDepthf(0.5f);
    glClearStencil(values[x]);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  }
  glDisable(GL_SCISSOR_TEST);
}

// Every row of column x has colour `colour[x]` and stencil `stencil[x]`.
void expect(const int (&colour)[kW], const int (&stencil)[kW]) {
  uint8_t c[kW * kW][4];
  uint32_t d[kW * kW];
  glReadPixels(0, 0, kW, kW, GL_RGBA, GL_UNSIGNED_BYTE, c);
  glReadPixels(0, 0, kW, kW, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, d);
  CHECK(glGetError() == GL_NO_ERROR);
  for (int i = 0; i < kW * kW; ++i) {
    const int x = i % kW;
    if (c[i][0] != colour[x] || int(d[i] & 0xFF) != stencil[x]) {
      printf("column %d row %d: colour %d stencil %d, want %d %d\n", x, i / kW, c[i][0],
             int(d[i] & 0xFF), colour[x], stencil[x]);
      CHECK(!"the column's colour and stencil");
    }
  }
}

bool compare(GLenum func, int a, int b) {
  switch (func) {
    case GL_NEVER: return false;
    case GL_LESS: return a < b;
    case GL_EQUAL: return a == b;
    case GL_LEQUAL: return a <= b;
    case GL_GREATER: return a > b;
    case GL_NOTEQUAL: return a != b;
    case GL_GEQUAL: return a >= b;
    default: return true;
  }
}

int apply(GLenum op, int s, int ref) {
  switch (op) {
    case GL_ZERO: return 0;
    case GL_REPLACE: return ref;
    case GL_INCR: return s < 255 ? s + 1 : 255;
    case GL_DECR: return s > 0 ? s - 1 : 0;
    case GL_INVERT: return ~s & 0xFF;
    case GL_INCR_WRAP: return (s + 1) & 0xFF;
    case GL_DECR_WRAP: return (s - 1) & 0xFF;
    default: return s;  // GL_KEEP
  }
}

const int kValues[kW] = {0x00, 0x03, 0x04, 0x23, 0x5A, 0xA5, 0xFE, 0xFF};

// The compare functions with references and value masks, the reference clamped to 8 bits.
void compares() {
  const struct {
    int ref;
    uint32_t mask;
  } cases[] = {{0x23, 0xFF}, {0x13, 0x0F}, {0xA5, 0xF0}, {300, 0xFF}, {-4, 0xFF}, {0x5A, 0}};
  for (GLenum func = GL_NEVER; func <= GL_ALWAYS; ++func)
    for (const auto& k : cases) {
      snprintf(what, sizeof what, "func 0x%x ref %d mask 0x%x", func, k.ref, k.mask);
      fill(kValues);
      glEnable(GL_STENCIL_TEST);
      glStencilFunc(func, k.ref, k.mask);
      glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
      draw(0.0f, 200);
      const int ref = k.ref < 0 ? 0 : k.ref > 255 ? 255 : k.ref;
      int colour[kW];
      for (int x = 0; x < kW; ++x)
        colour[x] = compare(func, ref & int(k.mask & 0xFF), kValues[x] & int(k.mask)) ? 200 : 0;
      expect(colour, kValues);
    }
}

// Every op in each of the three places, the other two different from it, and the write mask.
void ops() {
  const GLenum all[8] = {GL_KEEP, GL_ZERO,   GL_REPLACE,   GL_INCR,
                         GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
  constexpr int kRef = 0x3C;
  for (uint32_t mask : {0xFFu, 0x0Fu, 0xA0u, 0x00u})
    for (int place = 0; place < 3; ++place)  // stencil fails, depth fails, both pass
      for (int o = 0; o < 8; ++o) {
        snprintf(what, sizeof what, "op 0x%x place %d write mask 0x%x", all[o], place, mask);
        fill(kValues);
        GLenum set[3] = {all[(o + 1) % 8], all[(o + 3) % 8], all[(o + 5) % 8]};
        set[place] = all[o];
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(place == 0 ? GL_NEVER : GL_ALWAYS, kRef, 0xFF);
        glStencilOp(set[0], set[1], set[2]);
        glStencilMask(mask);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_FALSE);
        draw(place == 1 ? 0.5f : -0.5f, 200);  // behind or in front of the buffer's 0.5
        glDisable(GL_DEPTH_TEST);
        int colour[kW], stencil[kW];
        for (int x = 0; x < kW; ++x) {
          colour[x] = place == 2 ? 200 : 0;
          stencil[x] = int((uint32_t(apply(all[o], kValues[x], kRef)) & mask) |
                           (uint32_t(kValues[x]) & ~mask & 0xFF));
        }
        expect(colour, stencil);
      }
  // With the depth test off the depth test passes: the third op.
  snprintf(what, sizeof what, "depth test off");
  fill(kValues);
  glEnable(GL_STENCIL_TEST);
  glStencilMask(0xFF);
  glStencilFunc(GL_ALWAYS, kRef, 0xFF);
  glStencilOp(GL_ZERO, GL_INVERT, GL_REPLACE);
  draw(0.5f, 200);
  const int colour[kW] = {200, 200, 200, 200, 200, 200, 200, 200};
  const int stencil[kW] = {kRef, kRef, kRef, kRef, kRef, kRef, kRef, kRef};
  expect(colour, stencil);
  // The same state in the next command buffer is set there again.
  snprintf(what, sizeof what, "a new command buffer");
  glFinish();
  glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
  draw(0.0f, 100);
  glFinish();
  draw(0.0f, 90);
  const int again[kW] = {90, 90, 90, 90, 90, 90, 90, 90};
  const int up[kW] = {kRef + 2, kRef + 2, kRef + 2, kRef + 2, kRef + 2, kRef + 2, kRef + 2, kRef + 2};
  expect(again, up);
}

// Each part of the state changed between two draws of one command buffer: nothing is read between.
void changes() {
  for (int part = 0; part < 5; ++part) {
    snprintf(what, sizeof what, "change of part %d between draws", part);
    fill(kValues);
    GLenum func = GL_ALWAYS, pass = GL_REPLACE;
    int ref = 0x3C;
    uint32_t value_mask = 0xFF, write_mask = 0xFF;
    int colour[kW], stencil[kW];
    for (int x = 0; x < kW; ++x) colour[x] = 0, stencil[x] = kValues[x];
    glEnable(GL_STENCIL_TEST);
    for (int i = 0; i < 2; ++i) {
      if (i == 1) {
        if (part == 0) func = GL_EQUAL, ref = 0x3C;
        if (part == 1) ref = 0x81;
        if (part == 2) func = GL_EQUAL, value_mask = 0;
        if (part == 3) write_mask = 0x0F, ref = 0x3C;
        if (part == 4) pass = GL_INVERT;
      }
      glStencilFunc(func, ref, value_mask);
      glStencilOp(GL_KEEP, GL_KEEP, pass);
      glStencilMask(write_mask);
      draw(0.0f, 100 + i);
      for (int x = 0; x < kW; ++x)
        if (compare(func, ref & int(value_mask), stencil[x] & int(value_mask))) {
          colour[x] = 100 + i;
          stencil[x] = int((uint32_t(apply(pass, stencil[x], ref)) & write_mask) |
                           (uint32_t(stencil[x]) & ~write_mask & 0xFF));
        }
    }
    expect(colour, stencil);
  }
}

// A pass whose first draw leaves the depth image alone (no load, no store) and a later one that
// tests the stencil, and the other way round: the stencil of before the pass is there, and what
// the pass wrote stays.
void idle_passes() {
  int want_colour[kW], want_stencil[kW];
  for (int x = 0; x < kW; ++x) {
    want_colour[x] = kValues[x] == 0x23 ? 200 : 50;
    want_stencil[x] = kValues[x] == 0x23 ? 0x24 : kValues[x];
  }
  for (int order = 0; order < 2; ++order) {
    snprintf(what, sizeof what, "idle pass, order %d", order);
    fill(kValues);
    glFinish();  // the clears' pass has ended
    for (int i = 0; i < 2; ++i) {
      if ((i == 0) == (order == 0)) {
        glDisable(GL_STENCIL_TEST);
        draw(0.0f, 50);
      } else {
        glEnable(GL_STENCIL_TEST);
        glStencilMask(0xFF);
        glStencilFunc(GL_EQUAL, 0x23, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
        draw(0.0f, 200);
      }
    }
    if (order == 1) {  // the draw with the test off came last and covers the colour
      int colour[kW] = {50, 50, 50, 50, 50, 50, 50, 50};
      expect(colour, want_stencil);
    } else {
      expect(want_colour, want_stencil);
    }
  }
  // A pass of idle draws alone leaves the stencil where it was.
  snprintf(what, sizeof what, "idle pass alone");
  fill(kValues);
  glFinish();
  draw(0.0f, 50);
  glFinish();
  const int colour[kW] = {50, 50, 50, 50, 50, 50, 50, 50};
  expect(colour, kValues);
}

void without_stencil() {
  snprintf(what, sizeof what, "no stencil attachment");
  target(false);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_STENCIL_TEST);
  glStencilFunc(GL_NEVER, 1, 0xFF);
  glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
  draw(0.0f, 200);
  uint8_t c[kW * kW][4];
  glReadPixels(0, 0, kW, kW, GL_RGBA, GL_UNSIGNED_BYTE, c);
  CHECK(glGetError() == GL_NO_ERROR);
  for (int i = 0; i < kW * kW; ++i) CHECK(c[i][0] == 200);
}

// `call` for one face, in a process of its own: it must stop by name.
void stops(const char* call) {
  snprintf(what, sizeof what, "%s for one face", call);
  int err[2];
  CHECK(pipe(err) == 0);
  const pid_t child = fork();
  if (child == 0) {
    dup2(err[1], 2);
    close(err[0]), close(err[1]);
    execl("/proc/self/exe", "g_stencil", call, static_cast<char*>(nullptr));
    _exit(9);
  }
  close(err[1]);
  std::string said;
  char buf[512];
  for (ssize_t n; (n = read(err[0], buf, sizeof buf)) > 0;) said.append(buf, size_t(n));
  close(err[0]);
  int status = 0;
  waitpid(child, &status, 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3);
  CHECK(said.find(std::string("vkgl: STOP ") + call + " for one face") != std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) {
    context();
    if (strcmp(argv[1], "glStencilFuncSeparate") == 0)
      glStencilFuncSeparate(GL_FRONT, GL_ALWAYS, 0, 0xFF);
    if (strcmp(argv[1], "glStencilOpSeparate") == 0)
      glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_KEEP);
    if (strcmp(argv[1], "glStencilMaskSeparate") == 0) glStencilMaskSeparate(GL_FRONT, 0xFF);
    return 0;
  }
  // The children first: nothing of Vulkan is in this process yet.
  stops("glStencilFuncSeparate");
  stops("glStencilOpSeparate");
  stops("glStencilMaskSeparate");
  context();
  program();
  target(true);
  compares();
  ops();
  changes();
  idle_passes();
  // Both faces by name is the same as the calls without.
  snprintf(what, sizeof what, "GL_FRONT_AND_BACK");
  fill(kValues);
  glEnable(GL_STENCIL_TEST);
  glStencilMaskSeparate(GL_FRONT_AND_BACK, 0x0F);
  glStencilFuncSeparate(GL_FRONT_AND_BACK, GL_ALWAYS, 0xFF, 0xFF);
  glStencilOpSeparate(GL_FRONT_AND_BACK, GL_KEEP, GL_KEEP, GL_REPLACE);
  draw(0.0f, 200);
  int colour[kW], stencil[kW];
  for (int x = 0; x < kW; ++x) colour[x] = 200, stencil[x] = kValues[x] | 0x0F;
  expect(colour, stencil);
  without_stencil();
  printf("PASS stencil\n");
  return 0;
}
