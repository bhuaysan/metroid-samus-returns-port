// The replay's OpenGL ES 3.2 calls (glCopyImageSubData, glEnablei/glDisablei, glColorMaski)
// through runtime/pica/replay/glcompat.h, on the context glcompat made: 3.2 where it exists, 3.1
// with PICA_GL_ES31=1 (tests/pica/run.sh runs this program both ways). Each call is checked by
// what GL reports afterwards, not by the call.
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <dlfcn.h>
#include <initializer_list>
#include <stdlib.h>
#include <string.h>

#include "calls.h"
#include "egl.h"
#include "glcompat.h"
#include "pica_test.h"

// Which entry points the renderer reaches: the core ones (this executable's definitions below
// stand in front of GL's and call them) or the extensions' (eglGetProcAddress is stood in front of
// too, and hands out counting functions). A run on 3.1 must use only the extensions', a run on 3.2
// only the core ones, which the pictures cannot tell (Mesa has both on either context).
enum Call { kCopy, kEnablei, kDisablei, kMaski, kCalls };
unsigned g_core[kCalls], g_ext[kCalls];

extern "C" GL_APICALL void GL_APIENTRY glCopyImageSubData(GLuint a, GLenum b, GLint c, GLint d,
                                                          GLint e, GLint f, GLuint g, GLenum h,
                                                          GLint i, GLint j, GLint k, GLint l,
                                                          GLsizei m, GLsizei n, GLsizei o) {
  static decltype(&glCopyImageSubData) real;
  if (real == nullptr) real = reinterpret_cast<decltype(real)>(dlsym(RTLD_NEXT, "glCopyImageSubData"));
  ++g_core[kCopy];
  real(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o);
}
extern "C" GL_APICALL void GL_APIENTRY glEnablei(GLenum cap, GLuint index) {
  static decltype(&glEnablei) real;
  if (real == nullptr) real = reinterpret_cast<decltype(real)>(dlsym(RTLD_NEXT, "glEnablei"));
  ++g_core[kEnablei];
  real(cap, index);
}
extern "C" GL_APICALL void GL_APIENTRY glDisablei(GLenum cap, GLuint index) {
  static decltype(&glDisablei) real;
  if (real == nullptr) real = reinterpret_cast<decltype(real)>(dlsym(RTLD_NEXT, "glDisablei"));
  ++g_core[kDisablei];
  real(cap, index);
}
extern "C" GL_APICALL void GL_APIENTRY glColorMaski(GLuint index, GLboolean r, GLboolean g,
                                                    GLboolean b, GLboolean a) {
  static decltype(&glColorMaski) real;
  if (real == nullptr) real = reinterpret_cast<decltype(real)>(dlsym(RTLD_NEXT, "glColorMaski"));
  ++g_core[kMaski];
  real(index, r, g, b, a);
}

namespace {
using Proc = __eglMustCastToProperFunctionPointerType;
Proc g_real_ext[kCalls];
void ext_copy(GLuint a, GLenum b, GLint c, GLint d, GLint e, GLint f, GLuint g, GLenum h, GLint i,
              GLint j, GLint k, GLint l, GLsizei m, GLsizei n, GLsizei o) {
  ++g_ext[kCopy];
  reinterpret_cast<decltype(&ext_copy)>(g_real_ext[kCopy])(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o);
}
void ext_enablei(GLenum cap, GLuint index) {
  ++g_ext[kEnablei];
  reinterpret_cast<decltype(&ext_enablei)>(g_real_ext[kEnablei])(cap, index);
}
void ext_disablei(GLenum cap, GLuint index) {
  ++g_ext[kDisablei];
  reinterpret_cast<decltype(&ext_disablei)>(g_real_ext[kDisablei])(cap, index);
}
void ext_maski(GLuint index, GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
  ++g_ext[kMaski];
  reinterpret_cast<decltype(&ext_maski)>(g_real_ext[kMaski])(index, r, g, b, a);
}
}  // namespace

extern "C" Proc eglGetProcAddress(const char* name) {
  static Proc (*real)(const char*);
  if (real == nullptr) real = reinterpret_cast<decltype(real)>(dlsym(RTLD_NEXT, "eglGetProcAddress"));
  struct Hook {
    const char* name;
    Call call;
    Proc wrapper;
  };
  const Hook hooks[] = {
      {"glCopyImageSubDataEXT", kCopy, reinterpret_cast<Proc>(&ext_copy)},
      {"glEnableiEXT", kEnablei, reinterpret_cast<Proc>(&ext_enablei)},
      {"glDisableiEXT", kDisablei, reinterpret_cast<Proc>(&ext_disablei)},
      {"glColorMaskiEXT", kMaski, reinterpret_cast<Proc>(&ext_maski)},
  };
  for (const Hook& h : hooks)
    if (strcmp(name, h.name) == 0) {
      g_real_ext[h.call] = real(name);
      return g_real_ext[h.call] != nullptr ? h.wrapper : nullptr;
    }
  return real(name);
}

namespace {

// glIsEnabledi is 3.2 core, GL_EXT_draw_buffers_indexed's glIsEnablediEXT on 3.1.
bool enabled_i(GLenum cap, GLuint index) {
  if (glcompat::minor() >= 2) return glIsEnabledi(cap, index) == GL_TRUE;
  using Fn = GLboolean (*)(GLenum, GLuint);
  const Fn f = reinterpret_cast<Fn>(eglGetProcAddress("glIsEnablediEXT"));
  return f != nullptr && f(cap, index) == GL_TRUE;
}

GLuint texture(const uint32_t* px) {
  GLuint t = 0;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
  if (px != nullptr) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, px);
  return t;
}

}  // namespace

int main() {
  // The pure part: which extension a 3.1 context is held to (EXT or OES), nothing on 3.2.
  const char* both = "GL_EXT_copy_image GL_EXT_draw_buffers_indexed";
  CHECK(glcompat::missing_extension(2, "") == nullptr);
  CHECK(glcompat::missing_extension(1, both) == nullptr);
  CHECK(glcompat::missing_extension(1,
                                    "GL_OES_copy_image GL_OES_draw_buffers_indexed") == nullptr);
  CHECK(strcmp(glcompat::missing_extension(1, "GL_EXT_draw_buffers_indexed"),
               "GL_EXT_copy_image") == 0);
  CHECK(strcmp(glcompat::missing_extension(1, "GL_EXT_copy_image"),
               "GL_EXT_draw_buffers_indexed") == 0);
  // a name that only contains the extension's is not the extension
  CHECK(glcompat::missing_extension(1,
                                    "XGL_EXT_copy_image_2 GL_EXT_draw_buffers_indexed") != nullptr);

  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no OpenGL ES context: %s\n", why);
  CHECK(opened);
  const char* env = getenv("PICA_GL_ES31");
  const bool forced = env != nullptr && env[0] == '1';
  const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
  printf("context: %s (glcompat minor %d, forced %d)\n", version, glcompat::minor(), forced);
  // a forced run is on 3.1 (Mesa still names its highest version in GL_VERSION there)
  CHECK(strstr(version, "OpenGL ES 3.") != nullptr && glcompat::minor() >= 1);
  if (forced) CHECK(glcompat::minor() == 1);

  // glEnablei / glDisablei: attachment 1 only
  glEnable(GL_BLEND);
  CHECK(enabled_i(GL_BLEND, 0) && enabled_i(GL_BLEND, 1));
  glcompat::disablei(GL_BLEND, 1);
  CHECK(enabled_i(GL_BLEND, 0) && !enabled_i(GL_BLEND, 1));
  glcompat::enablei(GL_BLEND, 1);
  CHECK(enabled_i(GL_BLEND, 1));
  glcompat::disablei(GL_BLEND, 0);
  CHECK(!enabled_i(GL_BLEND, 0) && enabled_i(GL_BLEND, 1));
  glDisable(GL_BLEND);

  // glColorMaski: attachment 1's mask only
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glcompat::colour_maski(1, false, true, false, true);
  GLboolean m[4];
  glGetBooleani_v(GL_COLOR_WRITEMASK, 1, m);
  CHECK(!m[0] && m[1] && !m[2] && m[3]);
  glGetBooleani_v(GL_COLOR_WRITEMASK, 0, m);
  CHECK(m[0] && m[1] && m[2] && m[3]);

  // glCopyImageSubData: a 4x4 texture into another, read back through a framebuffer
  uint32_t src_px[16], out[16];
  for (uint32_t i = 0; i < 16; ++i) src_px[i] = 0xFF000000u | (i * 0x101011u);
  const GLuint src = texture(src_px), dst = texture(nullptr);
  glcompat::copy_image_sub_data(src, GL_TEXTURE_2D, 0, 0, 0, 0, dst, GL_TEXTURE_2D, 0, 0, 0, 0, 4, 4,
                                1);
  GLuint fbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst, 0);
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  memset(out, 0, sizeof out);
  glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, out);
  CHECK(memcmp(out, src_px, sizeof out) == 0);
  CHECK(glGetError() == GL_NO_ERROR);

  // The call layer's own call sites (calls::Log, direct and listed): the entry points reached
  // are the extensions' on 3.1 and only the core ones on 3.2.
  memset(g_core, 0, sizeof g_core);
  memset(g_ext, 0, sizeof g_ext);
  for (const bool listed : {false, true}) {
    calls::Log log;
    log.set_on(listed);
    log.enablei(GL_BLEND, 1);
    log.disablei(GL_BLEND, 1);
    log.colour_maski(1, true, false, true, false);
    log.run();
  }
  unsigned core = 0, ext = 0;
  for (unsigned i : {unsigned(kEnablei), unsigned(kDisablei), unsigned(kMaski)}) {
    core += g_core[i], ext += g_ext[i];
    CHECK((forced ? g_ext[i] : g_core[i]) == 2 && (forced ? g_core[i] : g_ext[i]) == 0);
  }
  CHECK(forced ? core == 0 && ext == 6 : ext == 0 && core == 6);
  glGetBooleani_v(GL_COLOR_WRITEMASK, 1, m);
  CHECK(m[0] && !m[1] && m[2] && !m[3]);  // and they did their work
  return pass("es31");
}
