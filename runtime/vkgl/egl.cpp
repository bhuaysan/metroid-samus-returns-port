// The egl* functions over vkgl: a display with no surface of its own, contexts that share their
// objects, one Vulkan device in the process. A window's surface is not here yet: it becomes a
// swapchain behind eglCreateWindowSurface, eglSwapBuffers and eglQuerySurface.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdio.h>
#include <string.h>

#include <mutex>

#include "state.h"

namespace {

using namespace vkgl;

struct EglContext {
  Context gl;
  bool current = false, destroyed = false;
};
struct Surface {
  EGLint width, height;
};

std::mutex g_mu;  // which context is current where
thread_local EglContext* t_egl = nullptr;
thread_local EGLSurface t_draw = EGL_NO_SURFACE;
thread_local EGLint t_error = EGL_SUCCESS;
thread_local EGLDisplay t_display = EGL_NO_DISPLAY;

char g_display_tag, g_config_tag;
EGLDisplay const kDisplay = &g_display_tag;
EGLConfig const kConfig = &g_config_tag;

EGLBoolean fail(EGLint e) {
  t_error = e;
  return EGL_FALSE;
}

// g_mu held; the context is current nowhere.
void destroy(EglContext* c) {
  Context* before = t_context;
  t_context = &c->gl;
  if (c->gl.program_held != nullptr) program_release(c->gl.program_held);
  t_context = before;
  delete c;
}

void release_current() {
  if (t_egl == nullptr) return;
  EglContext* old = t_egl;
  t_egl = nullptr, t_context = nullptr;
  old->current = false;
  if (old->destroyed) destroy(old);
}

}  // namespace

EGLint eglGetError() {
  const EGLint e = t_error;
  t_error = EGL_SUCCESS;
  return e;
}

EGLDisplay eglGetPlatformDisplay(EGLenum platform, void* native, const EGLAttrib*) {
  if (platform != EGL_PLATFORM_SURFACELESS_MESA || native != EGL_DEFAULT_DISPLAY) {
    t_error = EGL_BAD_PARAMETER;
    return EGL_NO_DISPLAY;
  }
  return kDisplay;
}
EGLDisplay eglGetDisplay(EGLNativeDisplayType) { return kDisplay; }

EGLBoolean eglInitialize(EGLDisplay display, EGLint* major, EGLint* minor) {
  if (display != kDisplay) return fail(EGL_BAD_DISPLAY);
  const char* why = "";
  if (!open_device(&why)) {
    fprintf(stderr, "vkgl: eglInitialize: %s\n", why);
    return fail(EGL_NOT_INITIALIZED);
  }
  if (major != nullptr) *major = 1;
  if (minor != nullptr) *minor = 5;
  return EGL_TRUE;
}
EGLBoolean eglTerminate(EGLDisplay) { return EGL_TRUE; }

const char* eglQueryString(EGLDisplay display, EGLint name) {
  if (display == EGL_NO_DISPLAY && name == EGL_EXTENSIONS)
    return "EGL_EXT_client_extensions EGL_EXT_platform_base EGL_MESA_platform_surfaceless";
  if (display != kDisplay) {
    t_error = EGL_BAD_DISPLAY;
    return nullptr;
  }
  if (name == EGL_EXTENSIONS) return "EGL_KHR_create_context EGL_KHR_surfaceless_context";
  if (name == EGL_VERSION) return "1.5 vkgl";
  return "vkgl";
}

EGLBoolean eglBindAPI(EGLenum api) {
  return api == EGL_OPENGL_ES_API ? EGL_TRUE : fail(EGL_BAD_PARAMETER);
}

EGLBoolean eglChooseConfig(EGLDisplay display, const EGLint*, EGLConfig* configs, EGLint size,
                           EGLint* count) {
  if (display != kDisplay) return fail(EGL_BAD_DISPLAY);
  if (configs != nullptr && size > 0) configs[0] = kConfig;
  *count = configs != nullptr && size <= 0 ? 0 : 1;
  return EGL_TRUE;
}

EGLBoolean eglGetConfigAttrib(EGLDisplay, EGLConfig config, EGLint attribute, EGLint* value) {
  if (config != kConfig) return fail(EGL_BAD_CONFIG);
  switch (attribute) {
    case EGL_RED_SIZE:
    case EGL_GREEN_SIZE:
    case EGL_BLUE_SIZE:
    case EGL_ALPHA_SIZE: *value = 8; break;
    case EGL_NATIVE_VISUAL_ID: *value = 1; break;  // WINDOW_FORMAT_RGBA_8888
    case EGL_SURFACE_TYPE: *value = EGL_PBUFFER_BIT | EGL_WINDOW_BIT; break;
    case EGL_RENDERABLE_TYPE: *value = EGL_OPENGL_ES3_BIT; break;
    case EGL_DEPTH_SIZE:
    case EGL_STENCIL_SIZE:
    case EGL_SAMPLES: *value = 0; break;
    default: return fail(EGL_BAD_ATTRIBUTE);
  }
  return EGL_TRUE;
}

EGLContext eglCreateContext(EGLDisplay display, EGLConfig, EGLContext, const EGLint* attribs) {
  if (display != kDisplay) {
    t_error = EGL_BAD_DISPLAY;
    return EGL_NO_CONTEXT;
  }
  for (const EGLint* a = attribs; a != nullptr && a[0] != EGL_NONE; a += 2) {
    const bool major = a[0] == EGL_CONTEXT_MAJOR_VERSION;
    const bool minor = a[0] == EGL_CONTEXT_MINOR_VERSION;
    if ((major && a[1] != 3) || (minor && a[1] > 2) || (!major && !minor)) {
      t_error = EGL_BAD_MATCH;
      return EGL_NO_CONTEXT;
    }
  }
  // Every context shares with every other: the objects are the process's (state.h).
  return new EglContext;
}

EGLBoolean eglMakeCurrent(EGLDisplay display, EGLSurface draw, EGLSurface read,
                          EGLContext context_) {
  if (display != kDisplay) return fail(EGL_BAD_DISPLAY);
  EglContext* c = static_cast<EglContext*>(context_);
  if (c == nullptr && (draw != EGL_NO_SURFACE || read != EGL_NO_SURFACE))
    return fail(EGL_BAD_MATCH);
  std::lock_guard<std::mutex> lock(g_mu);
  if (c != nullptr && c != t_egl && c->current) return fail(EGL_BAD_ACCESS);
  if (c != t_egl) release_current();
  t_draw = draw;
  t_display = c != nullptr ? display : EGL_NO_DISPLAY;
  if (c != nullptr) {
    c->current = true;
    t_egl = c, t_context = &c->gl;
    const Surface* s = static_cast<const Surface*>(draw);
    if (s != nullptr && c->gl.viewport[2] == 0 && c->gl.viewport[3] == 0) {
      c->gl.viewport[2] = c->gl.scissor[2] = s->width;
      c->gl.viewport[3] = c->gl.scissor[3] = s->height;
    }
  }
  return EGL_TRUE;
}

EGLBoolean eglDestroyContext(EGLDisplay, EGLContext context_) {
  EglContext* c = static_cast<EglContext*>(context_);
  if (c == nullptr) return fail(EGL_BAD_CONTEXT);
  std::lock_guard<std::mutex> lock(g_mu);
  if (c->current) c->destroyed = true;
  else destroy(c);
  return EGL_TRUE;
}

EGLDisplay eglGetCurrentDisplay() { return t_display; }
EGLContext eglGetCurrentContext() { return t_egl; }
EGLSurface eglGetCurrentSurface(EGLint) { return t_draw; }

EGLBoolean eglReleaseThread() {
  std::lock_guard<std::mutex> lock(g_mu);
  release_current();
  t_draw = EGL_NO_SURFACE, t_display = EGL_NO_DISPLAY, t_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLSurface eglCreatePbufferSurface(EGLDisplay, EGLConfig, const EGLint* attribs) {
  Surface* s = new Surface{0, 0};
  for (const EGLint* a = attribs; a != nullptr && a[0] != EGL_NONE; a += 2) {
    if (a[0] == EGL_WIDTH) s->width = a[1];
    if (a[0] == EGL_HEIGHT) s->height = a[1];
  }
  return s;
}
EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint*) {
  stop("eglCreateWindowSurface", "window surfaces are not implemented yet");
}
EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface surface) {
  delete static_cast<Surface*>(surface);
  return EGL_TRUE;
}
EGLBoolean eglQuerySurface(EGLDisplay, EGLSurface surface, EGLint attribute, EGLint* value) {
  const Surface* s = static_cast<const Surface*>(surface);
  if (s == nullptr) return fail(EGL_BAD_SURFACE);
  if (attribute == EGL_WIDTH) *value = s->width;
  else if (attribute == EGL_HEIGHT) *value = s->height;
  else return fail(EGL_BAD_ATTRIBUTE);
  return EGL_TRUE;
}
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface) {
  stop("eglSwapBuffers", "window surfaces are not implemented yet");
}
EGLBoolean eglSwapInterval(EGLDisplay, EGLint) {
  stop("eglSwapInterval", "window surfaces are not implemented yet");
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name) {
  // The names glcompat.h asks a 3.1 context for, each the core function.
  using Fn = __eglMustCastToProperFunctionPointerType;
  struct Entry {
    const char* name;
    Fn fn;
  };
  static const Entry kEntries[] = {
      {"glCopyImageSubDataEXT", reinterpret_cast<Fn>(&glCopyImageSubData)},
      {"glEnableiEXT", reinterpret_cast<Fn>(&glEnablei)},
      {"glDisableiEXT", reinterpret_cast<Fn>(&glDisablei)},
      {"glColorMaskiEXT", reinterpret_cast<Fn>(&glColorMaski)},
      {"glIsEnablediEXT", reinterpret_cast<Fn>(&glIsEnabledi)},
  };
  for (const Entry& e : kEntries)
    if (strcmp(e.name, name) == 0) return e.fn;
  return nullptr;
}
