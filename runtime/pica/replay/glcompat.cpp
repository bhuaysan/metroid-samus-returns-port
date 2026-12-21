// OpenGL ES 3.2 or 3.1 for the replay's renderer (glcompat.h).
#include "glcompat.h"

#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>

namespace glcompat {
namespace {

std::atomic<int> g_minor{0};

bool force31() {
  static const bool on = [] {
    const char* v = getenv("PICA_GL_ES31");
    return v != nullptr && v[0] == '1';
  }();
  return on;
}

bool has(const char* list, const char* name) {
  if (list == nullptr) return false;
  const size_t n = strlen(name);
  for (const char* p = list; (p = strstr(p, name)) != nullptr; p += n)
    if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return true;
  return false;
}

// The four entry points, either the core ones (3.2) or the extensions' (3.1).
struct Table {
  PFNGLCOPYIMAGESUBDATAPROC copy;
  PFNGLENABLEIPROC enable_i;
  PFNGLDISABLEIPROC disable_i;
  PFNGLCOLORMASKIPROC mask_i;
};

void* proc(const char* a, const char* b) {
  void* f = reinterpret_cast<void*>(eglGetProcAddress(a));
  return f != nullptr ? f : reinterpret_cast<void*>(eglGetProcAddress(b));
}

const Table& table() {
  static const Table t = [] {
    Table r{glCopyImageSubData, glEnablei, glDisablei, glColorMaski};
    if (g_minor == 1) {
      r.copy = reinterpret_cast<PFNGLCOPYIMAGESUBDATAPROC>(
          proc("glCopyImageSubDataEXT", "glCopyImageSubDataOES"));
      r.enable_i = reinterpret_cast<PFNGLENABLEIPROC>(proc("glEnableiEXT", "glEnableiOES"));
      r.disable_i = reinterpret_cast<PFNGLDISABLEIPROC>(proc("glDisableiEXT", "glDisableiOES"));
      r.mask_i = reinterpret_cast<PFNGLCOLORMASKIPROC>(proc("glColorMaskiEXT", "glColorMaskiOES"));
      // prepare() has checked the extension string; a driver that advertises an extension and
      // lacks its entry point stops by name rather than calling null.
      if (r.copy == nullptr || r.enable_i == nullptr || r.disable_i == nullptr ||
          r.mask_i == nullptr) {
        printf("pica: STOP OpenGL ES 3.1 entry points of GL_EXT_copy_image or "
               "GL_EXT_draw_buffers_indexed not found\n");
        fflush(stdout);
        abort();
      }
    }
    return r;
  }();
  return t;
}

}  // namespace

EGLContext create_context(EGLDisplay display, EGLConfig config, EGLContext share) {
  const EGLint a32[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  const EGLint a31[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
  EGLContext ctx = force31() ? EGL_NO_CONTEXT : eglCreateContext(display, config, share, a32);
  if (ctx != EGL_NO_CONTEXT) {
    g_minor = 2;
    return ctx;
  }
  ctx = eglCreateContext(display, config, share, a31);
  if (ctx != EGL_NO_CONTEXT) g_minor = 1;
  return ctx;
}

int minor() { return g_minor; }

bool border_clamp() {
  static const bool off = [] {
    const char* v = getenv("PICA_GL_NO_BORDER_CLAMP");
    return v != nullptr && v[0] == '1';
  }();
  if (off) return false;
  if (g_minor != 1) return true;
  const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  return has(extensions, "GL_EXT_texture_border_clamp") ||
         has(extensions, "GL_OES_texture_border_clamp");
}

const char* missing_extension(int minor, const char* extensions) {
  if (minor != 1) return nullptr;
  if (!has(extensions, "GL_EXT_copy_image") && !has(extensions, "GL_OES_copy_image"))
    return "GL_EXT_copy_image";
  if (!has(extensions, "GL_EXT_draw_buffers_indexed") &&
      !has(extensions, "GL_OES_draw_buffers_indexed"))
    return "GL_EXT_draw_buffers_indexed";
  return nullptr;
}

bool prepare(const char** why) {
  const char* missing =
      missing_extension(g_minor, reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS)));
  if (missing != nullptr) {
    printf("pica: STOP OpenGL ES 3.1 context without %s\n", missing);
    fflush(stdout);
    *why = "an OpenGL ES 3.1 context without an extension the renderer needs";
    return false;
  }
  (void)table();
  return true;
}

void copy_image_sub_data(uint32_t src, uint32_t src_target, int32_t src_level, int32_t src_x,
                         int32_t src_y, int32_t src_z, uint32_t dst, uint32_t dst_target,
                         int32_t dst_level, int32_t dst_x, int32_t dst_y, int32_t dst_z,
                         int32_t w, int32_t h, int32_t d) {
  table().copy(src, src_target, src_level, src_x, src_y, src_z, dst, dst_target, dst_level, dst_x,
               dst_y, dst_z, w, h, d);
}
void enablei(uint32_t cap, uint32_t index) { table().enable_i(cap, index); }
void disablei(uint32_t cap, uint32_t index) { table().disable_i(cap, index); }
void colour_maski(uint32_t index, bool r, bool g, bool b, bool a) {
  table().mask_i(index, r, g, b, a);
}

}  // namespace glcompat
