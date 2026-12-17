// The headless context (egl.h). EGL_MESA_platform_surfaceless gives an EGLDisplay with no native
// surfaces, from eglGetPlatformDisplay with EGL_PLATFORM_SURFACELESS_MESA and EGL_DEFAULT_DISPLAY;
// support is read from the EGL_EXTENSIONS of EGL_NO_DISPLAY
// (https://registry.khronos.org/EGL/extensions/MESA/EGL_MESA_platform_surfaceless.txt).
// EGL_KHR_surfaceless_context allows eglMakeCurrent with EGL_NO_SURFACE for draw and read
// (https://registry.khronos.org/EGL/extensions/KHR/EGL_KHR_surfaceless_context.txt). Both pages
// are listed in docs/reference/SOURCES.md.
#include "egl.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include "glcompat.h"
#include <string.h>

namespace headless {
namespace {

bool has(const char* list, const char* name) {
  const size_t n = strlen(name);
  for (const char* p = list; p != nullptr && (p = strstr(p, name)) != nullptr; p += n)
    if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return true;
  return false;
}

}  // namespace

bool open(const char** why) {
  *why = "EGL has no surfaceless platform (EGL_MESA_platform_surfaceless)";
  if (!has(eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS), "EGL_MESA_platform_surfaceless"))
    return false;
  EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY,
                                             nullptr);
  *why = "eglInitialize failed on the surfaceless platform";
  if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) return false;
  *why = "the display cannot make a context current without a surface (EGL_KHR_surfaceless_context)";
  if (!has(eglQueryString(display, EGL_EXTENSIONS), "EGL_KHR_surfaceless_context")) return false;
  // The surfaceless platform has no window configs; any OpenGL ES 3 config will do, since we
  // render into our own framebuffer objects.
  const EGLint config_attribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                   EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLConfig config;
  EGLint count = 0;
  *why = "no OpenGL ES 3 config on the surfaceless platform";
  if (!eglBindAPI(EGL_OPENGL_ES_API) ||
      !eglChooseConfig(display, config_attribs, &config, 1, &count) || count != 1)
    return false;
  EGLContext context = glcompat::create_context(display, config, EGL_NO_CONTEXT);
  *why = "no OpenGL ES 3.2 or 3.1 context";
  if (context == EGL_NO_CONTEXT) return false;
  *why = "eglMakeCurrent without a surface failed";
  if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) return false;
  return glcompat::prepare(why);
}

const char* renderer() {
  const GLubyte* name = glGetString(GL_RENDERER);
  return name != nullptr ? reinterpret_cast<const char*>(name) : "(none)";
}

bool clear(uint32_t width, uint32_t height, const uint8_t rgba[4], const uint8_t top[4], uint8_t* out,
           const char** why) {
  GLuint buffer = 0, framebuffer = 0;
  glGenRenderbuffers(1, &buffer);
  glBindRenderbuffer(GL_RENDERBUFFER, buffer);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, GLsizei(width), GLsizei(height));
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, buffer);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  *why = "the RGBA8 framebuffer is not complete";
  if (ok) {
    glViewport(0, 0, GLsizei(width), GLsizei(height));
    glClearColor(rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f, rgba[3] / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    // The top row: GL's window coordinates start at the bottom left, so it is row height - 1.
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, GLsizei(height) - 1, GLsizei(width), 1);
    glClearColor(top[0] / 255.0f, top[1] / 255.0f, top[2] / 255.0f, top[3] / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, GLsizei(width), GLsizei(height), GL_RGBA, GL_UNSIGNED_BYTE, out);
    ok = glGetError() == GL_NO_ERROR;
    *why = "a GL call failed";
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteRenderbuffers(1, &buffer);
  // glReadPixels returns the bottom row first; the image's rows start at the top.
  for (uint32_t y = 0; ok && y < height / 2; ++y) {
    uint8_t* a = out + size_t(y) * width * 4;
    uint8_t* b = out + size_t(height - 1 - y) * width * 4;
    for (size_t i = 0; i < size_t(width) * 4; ++i) {
      const uint8_t t = a[i];
      a[i] = b[i], b[i] = t;
    }
  }
  return ok;
}

}  // namespace headless
