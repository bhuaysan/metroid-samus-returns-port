// vsync.h's functions from libandroid, by dlsym: AChoreographer_postVsyncCallback and the frame
// timelines are API 33, and the app installs from API 26.
#include <android/choreographer.h>
#include <android/looper.h>
#include <dlfcn.h>

#include "vsync.h"

namespace vsync {
namespace {

decltype(&ALooper_prepare) g_prepare;
decltype(&ALooper_pollOnce) g_poll_once;
decltype(&ALooper_wake) g_wake;
decltype(&AChoreographer_getInstance) g_instance;
decltype(&AChoreographer_postVsyncCallback) g_post;
decltype(&AChoreographerFrameCallbackData_getFrameTimelinesLength) g_length;
decltype(&AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos) g_expected;
decltype(&AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos) g_deadline;

// The callback vsync.cpp posted, and its argument: one is posted at a time.
void (*g_callback)(const void*, void*);

void on_vsync(const AChoreographerFrameCallbackData* data, void* arg) { g_callback(data, arg); }
const AChoreographerFrameCallbackData* data_of(const void* data) {
  return static_cast<const AChoreographerFrameCallbackData*>(data);
}

template <class F>
bool take(void* lib, F& f, const char* name) {
  f = reinterpret_cast<F>(dlsym(lib, name));
  return f != nullptr;
}

}  // namespace

const Api* api() {
  static const Api kApi = {
      [] { return static_cast<void*>(g_prepare(0)); },
      [] { g_poll_once(-1, nullptr, nullptr, nullptr); },
      [](void* looper) { g_wake(static_cast<ALooper*>(looper)); },
      [] { return static_cast<void*>(g_instance()); },
      [](void* c, void (*callback)(const void*, void*), void* arg) {
        g_callback = callback;
        g_post(static_cast<AChoreographer*>(c), on_vsync, arg);
      },
      [](const void* d) { return g_length(data_of(d)); },
      [](const void* d, size_t i) { return g_expected(data_of(d), i); },
      [](const void* d, size_t i) { return g_deadline(data_of(d), i); },
  };
  void* lib = dlopen("libandroid.so", RTLD_NOW);
  const bool all =
      lib != nullptr && take(lib, g_prepare, "ALooper_prepare") &&
      take(lib, g_poll_once, "ALooper_pollOnce") && take(lib, g_wake, "ALooper_wake") &&
      take(lib, g_instance, "AChoreographer_getInstance") &&
      take(lib, g_post, "AChoreographer_postVsyncCallback") &&
      take(lib, g_length, "AChoreographerFrameCallbackData_getFrameTimelinesLength") &&
      take(lib, g_expected,
           "AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos") &&
      take(lib, g_deadline, "AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos");
  return all ? &kApi : nullptr;
}

}  // namespace vsync
