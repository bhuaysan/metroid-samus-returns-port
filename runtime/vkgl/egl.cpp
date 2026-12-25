// The egl* functions over vkgl: a display with no surface of its own, contexts that share their
// objects, one Vulkan device in the process. A window surface is a swapchain (window.h); display
// times are VK_GOOGLE_display_timing's, under the names of the two Android extensions that have a
// counterpart in it. The compositor's timing has none, and is not offered.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdio.h>
#include <string.h>

#include <mutex>

#include "state.h"
#include "window.h"

namespace {

using namespace vkgl;

struct EglContext {
  Context gl;
  bool current = false, destroyed = false;
};
struct Surface {
  EGLint width, height;       // a pbuffer's
  Window* window = nullptr;   // a window surface's
  bool current = false;       // a window surface's, under g_mu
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

// The thread leaves its draw surface for `next`: what it recorded into a window's image and has
// not presented is submitted, so that the window can go.
void leave_surface(EGLSurface next) {
  Surface* s = static_cast<Surface*>(t_draw);
  if (s == nullptr || s == next || s->window == nullptr) return;
  window_leave(s->window);
  s->current = false;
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
    say("vkgl: eglInitialize: %s", why);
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
  if (name == EGL_EXTENSIONS)
    return dev.display_timing
               ? "EGL_KHR_create_context EGL_KHR_surfaceless_context "
                 "EGL_ANDROID_presentation_time EGL_ANDROID_get_frame_timestamps "
                 // The driver tells a picture's time only after later presents (window.h).
                 "EGL_VKGL_late_present_times"
               : "EGL_KHR_create_context EGL_KHR_surfaceless_context";
  if (name == EGL_VERSION) return "1.5 vkgl";
  return "vkgl";
}

EGLBoolean eglBindAPI(EGLenum api) {
  return api == EGL_OPENGL_ES_API ? EGL_TRUE : fail(EGL_BAD_PARAMETER);
}

EGLBoolean eglChooseConfig(EGLDisplay display, const EGLint*, EGLConfig* configs, EGLint size,
                           EGLint* count) {
  if (display != kDisplay) return fail(EGL_BAD_DISPLAY);
  if (dev.device == VK_NULL_HANDLE) return fail(EGL_NOT_INITIALIZED);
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
  Surface* surface = static_cast<Surface*>(draw);
  if (surface != nullptr && surface->window != nullptr && surface->current && draw != t_draw)
    return fail(EGL_BAD_ACCESS);
  leave_surface(c != nullptr ? draw : EGL_NO_SURFACE);
  if (c != t_egl) release_current();
  t_draw = c != nullptr ? draw : EGL_NO_SURFACE;
  t_display = c != nullptr ? display : EGL_NO_DISPLAY;
  if (c != nullptr) {
    c->current = true;
    t_egl = c, t_context = &c->gl;
    c->gl.window = surface != nullptr ? surface->window : nullptr;
    if (surface != nullptr) {
      surface->current = surface->window != nullptr;
      int width = surface->width, height = surface->height;
      if (surface->window != nullptr) window_size(surface->window, &width, &height);
      if (c->gl.viewport[2] == 0 && c->gl.viewport[3] == 0) {
        c->gl.viewport[2] = c->gl.scissor[2] = width;
        c->gl.viewport[3] = c->gl.scissor[3] = height;
      }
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
  leave_surface(EGL_NO_SURFACE);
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
EGLSurface eglCreateWindowSurface(EGLDisplay display, EGLConfig config, EGLNativeWindowType window,
                                  const EGLint*) {
  if (display != kDisplay || config != kConfig) {
    t_error = display != kDisplay ? EGL_BAD_DISPLAY : EGL_BAD_CONFIG;
    return EGL_NO_SURFACE;
  }
  WindowError error;
  Window* w = window_create(reinterpret_cast<void*>(window), &error);
  if (w == nullptr) {
    t_error = error == WindowError::kNativeWindow ? EGL_BAD_NATIVE_WINDOW : EGL_BAD_ALLOC;
    return EGL_NO_SURFACE;
  }
  return new Surface{0, 0, w, false};
}
// The surface is current on no thread; this may be another thread than the one that draws.
EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface surface) {
  Surface* s = static_cast<Surface*>(surface);
  if (s == nullptr) return fail(EGL_BAD_SURFACE);
  if (s->window != nullptr) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (s->current) stop("eglDestroySurface", "of a window surface that is current");
    window_destroy(s->window);
  }
  delete s;
  return EGL_TRUE;
}
EGLBoolean eglQuerySurface(EGLDisplay, EGLSurface surface, EGLint attribute, EGLint* value) {
  const Surface* s = static_cast<const Surface*>(surface);
  if (s == nullptr) return fail(EGL_BAD_SURFACE);
  int width = s->width, height = s->height;
  if (s->window != nullptr) window_size(s->window, &width, &height);
  if (attribute == EGL_WIDTH) *value = width;
  else if (attribute == EGL_HEIGHT) *value = height;
  else return fail(EGL_BAD_ATTRIBUTE);
  return EGL_TRUE;
}
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface surface) {
  Surface* s = static_cast<Surface*>(surface);
  if (s == nullptr || surface != t_draw) return fail(EGL_BAD_SURFACE);
  if (s->window == nullptr) return EGL_TRUE;
  return window_swap(s->window) ? EGL_TRUE : fail(EGL_BAD_NATIVE_WINDOW);
}
EGLBoolean eglSwapInterval(EGLDisplay, EGLint interval) {
  Surface* s = static_cast<Surface*>(t_draw);
  if (s == nullptr) return fail(EGL_BAD_SURFACE);
  if (s->window != nullptr) window_interval(s->window, interval < 0 ? 0 : interval);
  return EGL_TRUE;
}
EGLBoolean eglSurfaceAttrib(EGLDisplay, EGLSurface surface, EGLint attribute, EGLint value) {
  if (surface == nullptr) return fail(EGL_BAD_SURFACE);
  // The display times of every swapped picture are kept; there is nothing to turn on.
  if (attribute != EGL_TIMESTAMPS_ANDROID || (value != EGL_TRUE && value != EGL_FALSE))
    return fail(EGL_BAD_ATTRIBUTE);
  return dev.display_timing ? EGL_TRUE : fail(EGL_BAD_ATTRIBUTE);
}

namespace {

// EGL_ANDROID_get_frame_timestamps and EGL_ANDROID_presentation_time, over
// VK_GOOGLE_display_timing: of the frame's times it has the one a picture was shown.
Window* timed_window(EGLSurface surface) {
  const Surface* s = static_cast<const Surface*>(surface);
  return s != nullptr ? s->window : nullptr;
}
EGLBoolean next_frame_id(EGLDisplay, EGLSurface surface, uint64_t* id) {
  Window* w = timed_window(surface);
  if (w == nullptr) return fail(EGL_BAD_SURFACE);
  *id = window_next_frame(w);
  return EGL_TRUE;
}
EGLBoolean frame_timestamp_supported(EGLDisplay, EGLSurface surface, EGLint name) {
  return timed_window(surface) != nullptr && name == EGL_DISPLAY_PRESENT_TIME_ANDROID;
}
EGLBoolean frame_timestamps(EGLDisplay, EGLSurface surface, uint64_t id, EGLint n,
                            const EGLint* names, EGLnsecsANDROID* values) {
  Window* w = timed_window(surface);
  if (w == nullptr) return fail(EGL_BAD_SURFACE);
  for (EGLint i = 0; i < n; ++i)
    if (names[i] != EGL_DISPLAY_PRESENT_TIME_ANDROID) return fail(EGL_BAD_PARAMETER);
  int64_t time = 0;
  const Shown shown = window_present_time(w, id, &time);
  if (shown == Shown::kGone) return fail(EGL_BAD_ACCESS);  // no time is held for it
  for (EGLint i = 0; i < n; ++i)
    values[i] = shown == Shown::kKnown ? time : EGL_TIMESTAMP_PENDING_ANDROID;
  return EGL_TRUE;
}
// vkgl's own name: the display's refresh period (window.h), for an app that has its deadlines
// from elsewhere (app/jni/vsync.h), the compositor's timing being EGL's alone.
EGLBoolean refresh_duration(EGLDisplay, EGLSurface surface, int64_t* ns) {
  Window* w = timed_window(surface);
  if (w == nullptr) return fail(EGL_BAD_SURFACE);
  return window_refresh(w, ns) ? EGL_TRUE : fail(EGL_BAD_ACCESS);
}
EGLBoolean presentation_time(EGLDisplay, EGLSurface surface, EGLnsecsANDROID time) {
  Window* w = timed_window(surface);
  if (w == nullptr) return fail(EGL_BAD_SURFACE);
  window_present_at(w, time);
  return EGL_TRUE;
}

}  // namespace

namespace vkgl {
void ask_present_time(void* egl_surface, int64_t time) {
  presentation_time(EGL_NO_DISPLAY, egl_surface, time);
}
}  // namespace vkgl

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
      {"glGenQueriesEXT", reinterpret_cast<Fn>(&glGenQueries)},
      {"glBeginQueryEXT", reinterpret_cast<Fn>(&glBeginQuery)},
      {"glEndQueryEXT", reinterpret_cast<Fn>(&glEndQuery)},
      {"glGetQueryObjectuivEXT", reinterpret_cast<Fn>(&glGetQueryObjectuiv)},
      {"glGetQueryObjectui64vEXT", reinterpret_cast<Fn>(&glGetQueryObjectui64vEXT)},
  };
  static const Entry kTiming[] = {
      {"eglGetNextFrameIdANDROID", reinterpret_cast<Fn>(&next_frame_id)},
      {"eglGetFrameTimestampSupportedANDROID", reinterpret_cast<Fn>(&frame_timestamp_supported)},
      {"eglGetFrameTimestampsANDROID", reinterpret_cast<Fn>(&frame_timestamps)},
      {"eglPresentationTimeANDROID", reinterpret_cast<Fn>(&presentation_time)},
      {"eglGetRefreshCycleDurationVKGL", reinterpret_cast<Fn>(&refresh_duration)},
  };
  if (dev.display_timing)
    for (const Entry& e : kTiming)
      if (strcmp(e.name, name) == 0) return e.fn;
  for (const Entry& e : kEntries)
    if (strcmp(e.name, name) == 0) return e.fn;
  return nullptr;
}
