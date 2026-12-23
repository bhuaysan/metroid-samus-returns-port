// The display's vsync times from Android's choreographer (AChoreographer_postVsyncCallback,
// API 33): the newest frame timeline - when the display would show a picture and by when the
// picture must be ready for that - collected on a thread of its own (vsync.cpp) and read by the
// render thread without ever waiting for that thread. app_android.cpp gives them to the core
// where EGL has no compositor timing (the Vulkan build). Times are CLOCK_MONOTONIC ns. The
// choreographer is the app's, not a window's: there is one vsync for both panels, and the
// MEASURE panels line says how far apart their presents are (app.cpp).
#ifndef APP_JNI_VSYNC_H
#define APP_JNI_VSYNC_H

#include <stddef.h>
#include <stdint.h>

namespace vsync {

// libandroid's functions used here (vsync_android.cpp takes them by dlsym: the newest is API 33
// and the app runs from 26; the host's test has its own, tests/app/fake_choreographer.cpp).
struct Api {
  void* (*prepare)();         // ALooper_prepare: the calling thread's looper
  void (*poll)();             // ALooper_pollOnce, no time limit: runs callbacks, returns at a wake
  void (*wake)(void* looper); // ALooper_wake
  void* (*instance)();        // AChoreographer_getInstance, on the thread with the looper
  void (*post)(void* choreographer, void (*callback)(const void* data, void* arg), void* arg);
  // AChoreographerFrameCallbackData_get...: the timelines of one callback.
  size_t (*length)(const void* data);
  int64_t (*expected)(const void* data, size_t i);  // ...ExpectedPresentationTimeNanos
  int64_t (*deadline)(const void* data, size_t i);  // ...DeadlineNanos
};
const Api* api();  // nullptr: the platform has not all of them

// A callback older than this is not used: the callbacks have stopped.
constexpr int64_t kStaleNs = 250000000;

struct Timeline {
  int64_t deadline, expected;  // the earliest timeline of the newest callback
  size_t count;                // the timelines it had
};

// Callbacks from now on; waits up to `wait_ms` for one that comes after this call. False when
// none came.
bool start(int wait_ms);
// No more callbacks (the screens are gone).
void stop();
// The newest timeline; false when there is none, or it is older than kStaleNs.
bool latest(Timeline* t);

}  // namespace vsync

#endif  // APP_JNI_VSYNC_H
