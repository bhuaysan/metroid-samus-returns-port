// vkgl's window surfaces (runtime/vkgl/window.h) on VK_EXT_headless_surface: framebuffer 0's
// orientation, scissor and culling, the app's blit onto it, two windows in one frame, a remade
// swapchain, a swap without a draw, surfaces made again, a lost surface, the time query and the
// display times' names.
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include <vector>

#include "blit.h"
#include "vkgl.h"

namespace {

int g_failed = 0;
void check(bool ok, const char* what) {
  if (!ok) printf("FAIL %s\n", what), ++g_failed;
}
#define CHECK(x) check((x), #x)

constexpr uint32_t kRed = 0xFF0000FF, kGreen = 0xFF00FF00, kBlue = 0xFFFF0000, kBlack = 0xFF000000;

uint32_t pixel(int x, int y) {
  uint32_t p = 0;
  glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &p);
  return p;
}

GLuint program(const char* vs, const char* fs) {
  const GLuint p = glCreateProgram();
  const char* text[2] = {vs, fs};
  const GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
  for (int i = 0; i < 2; ++i) {
    const GLuint s = glCreateShader(kind[i]);
    glShaderSource(s, 1, &text[i], nullptr);
    glCompileShader(s);
    glAttachShader(p, s);
    glDeleteShader(s);
  }
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  CHECK(ok == GL_TRUE);
  return p;
}

// The lower left half of the viewport, counter-clockwise in GL.
const char* const kTriangle =
    "#version 300 es\n"
    "void main() {\n"
    "  vec2 p = vec2(gl_VertexID == 1 ? 1.0 : -1.0, gl_VertexID == 2 ? 1.0 : -1.0);\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "}\n";
const char* const kBlueShader =
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 colour;\n"
    "void main() { colour = vec4(0.0, 0.0, 1.0, 1.0); }\n";

// Red, green in GL's bottom left 8 x 4 by a scissored clear, a blue triangle in the viewport at
// (16, 8) 32 x 24 with back faces culled.
void picture(GLuint triangle, GLuint vao) {
  glDisable(GL_SCISSOR_TEST);
  glClearColor(1, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 8, 4);
  glClearColor(0, 1, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  glViewport(16, 8, 32, 24);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glUseProgram(triangle);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glDisable(GL_CULL_FACE);
}

// The picture in GL's coordinates (y up), whichever way the rows lie in memory.
void expect_picture(bool as_shown, int height, const char* what) {
  const auto at = [&](int x, int y) { return pixel(x, as_shown ? height - 1 - y : y); };
  const bool ok = at(0, 0) == kGreen && at(7, 3) == kGreen && at(8, 0) == kRed &&
                  at(0, 4) == kRed && at(0, height - 1) == kRed && at(17, 9) == kBlue &&
                  at(44, 9) == kBlue && at(17, 29) == kBlue && at(46, 30) == kRed &&
                  at(17, 7) == kRed;
  check(ok, what);
}

}  // namespace

int main() {
  const EGLDisplay display =
      eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
  CHECK(eglInitialize(display, nullptr, nullptr));
  const EGLint attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE,
                            EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_NONE};
  EGLConfig config = nullptr;
  EGLint n = 0;
  CHECK(eglChooseConfig(display, attribs, &config, 1, &n) && n == 1);
  const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
  EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
  CHECK(context != EGL_NO_CONTEXT);

  vkgl::HeadlessWindow a = {64, 48, false}, b = {32, 32, false};
  const auto window = [&](vkgl::HeadlessWindow* w) {
    return eglCreateWindowSurface(display, config, reinterpret_cast<EGLNativeWindowType>(w),
                                  nullptr);
  };
  vkgl::pair_swaps(true);
  EGLSurface sa = window(&a);
  vkgl::pair_swaps(false);
  EGLSurface sb = window(&b);
  CHECK(sa != EGL_NO_SURFACE && sb != EGL_NO_SURFACE);
  CHECK(eglMakeCurrent(display, sa, sa, context));
  EGLint width = 0, height = 0;
  CHECK(eglQuerySurface(display, sa, EGL_WIDTH, &width) && width == 64);
  CHECK(eglQuerySurface(display, sa, EGL_HEIGHT, &height) && height == 48);
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  GLuint vao;
  glGenVertexArrays(1, &vao);
  const GLuint triangle = program(kTriangle, kBlueShader);

  // Orientation, over more swaps than the swapchain has images.
  for (int i = 0; i < 8; ++i) {
    picture(triangle, vao);
    if (i % 4 == 3) {
      expect_picture(false, 48, "the window's picture read as GL has it");
      vkgl::read_window_rows_as_shown(true);
      expect_picture(true, 48, "the window's picture as it is shown");
      vkgl::read_window_rows_as_shown(false);
    }
    CHECK(eglSwapBuffers(display, sa));
  }

  // Back-to-back midpoint and endpoint. Exercise repeated acquisition and semaphore reuse.
  for (int i = 0; i < 12; ++i) {
    picture(triangle, vao);
    vkgl::pair_swaps(true);
    CHECK(eglSwapBuffers(display, sa));
    vkgl::pair_swaps(false);
    picture(triangle, vao);
    expect_picture(false, 48, "the second picture of a pair");
    CHECK(eglSwapBuffers(display, sa));
  }

  // The same draws offscreen give the same picture in GL's rows.
  GLuint fbo, rb;
  glGenFramebuffers(1, &fbo);
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 64, 48);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  picture(triangle, vao);
  expect_picture(false, 48, "the picture offscreen");
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  // The app's blit: the image's row 0 is the top of the window, turned as blit.h says.
  const GLuint blit = program(blit::kVertex, blit::kFragment);
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  // 2 x 2 texels: texel (p, r) is pixel p of row r, shown at x = r, y from the top = 1 - p.
  const uint32_t texels[4] = {kRed, kGreen, kBlue, kBlack};
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
  glViewport(0, 0, 64, 48);
  glUseProgram(blit);
  glUniform2i(glGetUniformLocation(blit, "size"), 2, 2);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  vkgl::read_window_rows_as_shown(true);  // row 0 is the top
  CHECK(pixel(1, 1) == kGreen);
  CHECK(pixel(62, 1) == kBlack);
  CHECK(pixel(1, 46) == kRed);
  CHECK(pixel(62, 46) == kBlue);
  vkgl::read_window_rows_as_shown(false);
  CHECK(eglSwapBuffers(display, sa));

  // Two windows in one frame: both drawn before either is swapped.
  glClearColor(0, 1, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  CHECK(eglMakeCurrent(display, sb, sb, context));
  glClearColor(0, 0, 1, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  CHECK(pixel(31, 31) == kBlue);
  CHECK(eglSwapBuffers(display, sb));
  CHECK(eglMakeCurrent(display, sa, sa, context));
  CHECK(pixel(5, 5) == kGreen);
  CHECK(eglSwapBuffers(display, sa));

  // A swap without a draw, then a draw again.
  CHECK(eglSwapBuffers(display, sa));
  CHECK(eglSwapBuffers(display, sa));
  picture(triangle, vao);
  expect_picture(false, 48, "after swaps without a draw");
  CHECK(eglSwapBuffers(display, sa));

  // The window changes its size: the swapchain is made again.
  a.width = 80, a.height = 60;
  picture(triangle, vao);
  CHECK(eglQuerySurface(display, sa, EGL_WIDTH, &width) && width == 80);
  expect_picture(false, 60, "in a remade swapchain");
  CHECK(eglSwapBuffers(display, sa));

  // Times: a pair around work, asked for without waiting until it is there.
  GLuint query;
  glGenQueries(1, &query);
  const auto result = reinterpret_cast<void (*)(GLuint, GLenum, GLuint64*)>(
      eglGetProcAddress("glGetQueryObjectui64vEXT"));
  CHECK(strstr(reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS)),
               "GL_EXT_disjoint_timer_query") != nullptr);
  CHECK(result != nullptr);
  for (int i = 0; i < 70 && result != nullptr; ++i) {  // past the pool's end
    glBeginQuery(GL_TIME_ELAPSED_EXT, query);
    picture(triangle, vao);
    glEndQuery(GL_TIME_ELAPSED_EXT);
    CHECK(eglSwapBuffers(display, sa));
    GLuint ready = 0;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT_AVAILABLE, &ready);
    GLuint64 ns = ~0ull;
    result(query, GL_QUERY_RESULT, &ns);
    CHECK(ns < 10000000000ull);
  }
  GLint disjoint = -1;
  glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
  CHECK(disjoint == 0);
  CHECK(glGetError() == GL_NO_ERROR);

  // Names: the compositor's timing is never offered; the rest only with the driver's extension.
  const char* extensions = eglQueryString(display, EGL_EXTENSIONS);
  const bool timing = strstr(extensions, "EGL_ANDROID_get_frame_timestamps") != nullptr;
  CHECK(eglGetProcAddress("eglGetCompositorTimingANDROID") == nullptr);
  CHECK((strstr(extensions, "EGL_VKGL_late_present_times") != nullptr) == timing);
  CHECK((eglGetProcAddress("eglGetRefreshCycleDurationVKGL") != nullptr) == timing);
  // The time asked for a picture goes with its present, and with that one alone. A swapchain is
  // used by one thread at a time: the next picture's first draw has waited for the present.
  CHECK(eglMakeCurrent(display, sa, sa, context));
  for (const int64_t asked : {int64_t(123456789012345), int64_t(0), int64_t(42)}) {
    picture(triangle, vao);
    if (asked != 0) vkgl::ask_present_time(sa, asked);
    CHECK(eglSwapBuffers(display, sa));
    picture(triangle, vao);
    CHECK(a.asked == asked);
    CHECK(eglSwapBuffers(display, sa));
    picture(triangle, vao);
    CHECK(a.asked == 0);
    CHECK(eglSwapBuffers(display, sa));  // nothing left drawn and not swapped
  }
  CHECK((eglGetProcAddress("eglGetNextFrameIdANDROID") != nullptr) == timing);
  CHECK((eglSurfaceAttrib(display, sa, EGL_TIMESTAMPS_ANDROID, EGL_TRUE) == EGL_TRUE) == timing);
  eglGetError();

  // A lost surface: draws are left out, the swap says so, and a new surface works.
  CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
  a.lost = true;
  CHECK(eglMakeCurrent(display, sa, sa, context));
  picture(triangle, vao);
  CHECK(glGetError() == GL_NO_ERROR);
  CHECK(!eglSwapBuffers(display, sa));
  CHECK(eglGetError() == EGL_BAD_NATIVE_WINDOW);

  // Surfaces made and destroyed again, with a picture drawn and not swapped, and the context too.
  for (int i = 0; i < 4; ++i) {
    CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
    CHECK(eglDestroySurface(display, sa));
    CHECK(eglDestroySurface(display, sb));
    a = {64, 48, false};
    sa = window(&a), sb = window(&b);
    CHECK(sa != EGL_NO_SURFACE && sb != EGL_NO_SURFACE);
    CHECK(eglMakeCurrent(display, sa, sa, context));
    picture(triangle, vao);
    expect_picture(false, 48, "on a surface made again");
    if (i % 2 == 0) CHECK(eglSwapBuffers(display, sa));
    CHECK(eglMakeCurrent(display, sb, sb, context));
    glClear(GL_COLOR_BUFFER_BIT);
  }
  CHECK(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
  CHECK(eglDestroySurface(display, sa));
  CHECK(eglDestroySurface(display, sb));
  CHECK(eglDestroyContext(display, context));
  eglReleaseThread();

  if (g_failed != 0) return 1;
  printf("PASS window\n");
  return 0;
}
