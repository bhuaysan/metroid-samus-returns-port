// Draws that move between two framebuffers with no image in common keep both passes open
// (runtime/vkgl/gl_framebuffer.cpp, g_parked). The pixels are those of the calls in their order:
// a draw that samples the other framebuffer's image while both are open, a clear, a copy, an
// occlusion query and a deleted texture included.
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "vkgl.h"

namespace {

#define CHECK(e)                                             \
  do {                                                       \
    if (!(e)) {                                              \
      printf("FAIL g_passes.cpp:%d %s\n", __LINE__, #e);     \
      exit(1);                                               \
    }                                                        \
  } while (0)

constexpr int kW = 8;
GLint at_add, at_sample;

void context() {
  EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
  CHECK(eglInitialize(d, nullptr, nullptr));
  const EGLint ca[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  const EGLContext c = eglCreateContext(d, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
  CHECK(eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c));
}

// A triangle over the viewport whose red is `add`, plus the sampled texture's when `sample`.
void program() {
  const char* const text[2] = {
      "#version 300 es\nvoid main() {\n"
      "  gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);\n"
      "}\n",
      "#version 300 es\nprecision highp float;\nuniform float add;\nuniform int sampled;\n"
      "uniform sampler2D tex;\nout vec4 c;\n"
      "void main() {\n  float r = add;\n"
      "  if (sampled != 0) r += texelFetch(tex, ivec2(gl_FragCoord.xy), 0).r;\n"
      "  c = vec4(r, 0.0, 0.0, 0.0);\n}\n"};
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
  at_add = glGetUniformLocation(p, "add");
  at_sample = glGetUniformLocation(p, "sampled");
  GLuint vao;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
}

struct Buffer {
  GLuint fbo, colour, depth;
};

GLuint texture(GLenum format) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexStorage2D(GL_TEXTURE_2D, 1, format, kW, kW);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  return t;
}

Buffer buffer() {
  Buffer b;
  b.colour = texture(GL_RGBA8), b.depth = texture(GL_DEPTH24_STENCIL8);
  glGenFramebuffers(1, &b.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, b.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b.colour, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, b.depth, 0);
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  return b;
}

void clear(const Buffer& b, int red) {
  glBindFramebuffer(GL_FRAMEBUFFER, b.fbo);
  glClearColor(float(red) / 255.0f, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// Adds `add` (of 255) to b's red, and the red of `from` when it is given.
void draw(const Buffer& b, int add, GLuint from = 0) {
  glBindFramebuffer(GL_FRAMEBUFFER, b.fbo);
  glUniform1f(at_add, float(add) / 255.0f);
  glUniform1i(at_sample, from != 0);
  glBindTexture(GL_TEXTURE_2D, from);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

#define EXPECT(b, red) expect(b, red, __LINE__)
void expect(const Buffer& b, int red, int line) {
  uint8_t c[kW * kW][4];
  glBindFramebuffer(GL_FRAMEBUFFER, b.fbo);
  glReadPixels(0, 0, kW, kW, GL_RGBA, GL_UNSIGNED_BYTE, c);
  CHECK(glGetError() == GL_NO_ERROR);
  for (int i = 0; i < kW * kW; ++i)
    if (c[i][0] != red) {
      printf("FAIL g_passes.cpp:%d pixel %d is %d, want %d\n", line, i, c[i][0], red);
      exit(1);
    }
}

}  // namespace

int main() {
  context();
  program();
  glViewport(0, 0, kW, kW);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  const Buffer a = buffer(), b = buffer(), c = buffer();

  // Turn and turn about: one pass each, not one a turn.
  clear(a, 0), clear(b, 0);
  draw(a, 1), draw(b, 2);
  const uint64_t passes = vkgl::stats().passes;
  for (int i = 0; i < 10; ++i) draw(a, 1), draw(b, 2);
  CHECK(vkgl::stats().passes == passes);
  EXPECT(a, 11);
  EXPECT(b, 22);

  // A draw samples the other's image while both are open; what that one gets later is not in it.
  clear(a, 0), clear(b, 0);
  draw(a, 1), draw(b, 2), draw(a, 1), draw(b, 2);
  draw(b, 0, a.colour);  // b = 4 + 2
  draw(a, 5);            // a = 7
  draw(b, 1);            // b = 7
  draw(a, 0, b.colour);  // a = 7 + 7
  draw(b, 1);            // b = 8
  EXPECT(a, 14);
  EXPECT(b, 8);

  // A clear and then a draw that samples an image drawn before, while the other pass waits: the
  // clear stays the start of the draw's pass, not a pass of its own. The image sampled is in no
  // pass (round 0) or in the one that waits (round 1).
  for (int round = 0; round < 2; ++round) {
    clear(c, 9);
    draw(c, 1);  // c = 10
    EXPECT(c, 10);
    clear(a, 0), clear(b, 0);
    draw(a, 3);
    const uint64_t before = vkgl::stats().passes;
    clear(b, 0);  // a's pass waits
    draw(b, 0, round == 0 ? c.colour : a.colour);
    CHECK(vkgl::stats().passes == before + 1);
    EXPECT(b, round == 0 ? 10 : 3);
    EXPECT(a, 3);
  }

  // As round 0, and then the waiting pass samples that image too: it was moved to be sampled after
  // the waiting pass, which must not run on before that.
  clear(c, 9), draw(c, 1);
  clear(a, 0), clear(b, 0);
  draw(a, 3);
  const uint64_t passes_then = vkgl::stats().passes;
  clear(b, 0);
  draw(b, 0, c.colour);
  draw(a, 0, c.colour);
  CHECK(vkgl::stats().passes == passes_then + 2);  // b's, and a's once more
  EXPECT(a, 13);
  EXPECT(b, 10);

  // A clear of one while the other waits, before and after its pass began.
  clear(a, 0), clear(b, 0);
  draw(a, 1), draw(b, 1), draw(a, 1);
  clear(b, 40);
  draw(b, 1), draw(a, 1);
  clear(c, 100);
  draw(a, 1), draw(c, 1), draw(b, 1);
  EXPECT(a, 4);
  EXPECT(b, 42);
  EXPECT(c, 101);

  // A copy between them and an upload, with both open.
  draw(a, 1), draw(b, 1), draw(a, 1), draw(b, 1);  // a 6, b 44
  glCopyImageSubData(a.colour, GL_TEXTURE_2D, 0, 0, 0, 0, c.colour, GL_TEXTURE_2D, 0, 0, 0, 0, kW,
                     kW, 1);
  draw(a, 1), draw(b, 1), draw(c, 1);
  EXPECT(a, 7);
  EXPECT(b, 45);
  EXPECT(c, 7);
  draw(a, 1), draw(b, 1), draw(a, 1);
  const uint32_t ten = 10;
  uint32_t words[kW * kW];
  for (uint32_t& w : words) w = ten;
  glBindTexture(GL_TEXTURE_2D, b.colour);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kW, kW, GL_RGBA, GL_UNSIGNED_BYTE, words);
  draw(a, 1), draw(b, 1);
  EXPECT(a, 10);
  EXPECT(b, 11);

  // An occlusion query counts the draws between its two ends only, wherever they go.
  GLuint query;
  glGenQueries(1, &query);
  clear(a, 0), clear(b, 0);
  draw(a, 1), draw(b, 1), draw(a, 1);
  glBeginQuery(GL_ANY_SAMPLES_PASSED, query);
  draw(b, 1), draw(a, 1), draw(b, 1);
  glEndQuery(GL_ANY_SAMPLES_PASSED);
  draw(a, 1), draw(b, 1);
  GLuint any = 0;
  glGetQueryObjectuiv(query, GL_QUERY_RESULT, &any);
  CHECK(any != 0);
  EXPECT(a, 4);
  EXPECT(b, 4);

  // The waiting one's texture deleted.
  clear(a, 0), clear(b, 0);
  draw(a, 1), draw(b, 1), draw(a, 1), draw(b, 1);
  glDeleteTextures(1, &a.colour);
  draw(b, 1), draw(c, 1);
  EXPECT(b, 3);
  EXPECT(c, 8);

  printf("PASS passes\n");
  return 0;
}
