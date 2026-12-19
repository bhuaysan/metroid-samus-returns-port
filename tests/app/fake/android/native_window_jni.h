// A host stand-in for <android/native_window_jni.h>: a window is counted from
// ANativeWindow_fromSurface (one reference) to ANativeWindow_release (tests/app/fake.h).
#pragma once

#include <jni.h>

struct ANativeWindow;

ANativeWindow* ANativeWindow_fromSurface(JNIEnv* env, jobject surface);
void ANativeWindow_release(ANativeWindow* window);
