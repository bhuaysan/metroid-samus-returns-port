// The program list linked before play, on Android (the rules in shader_prep.h, the linking in
// shader_link.h): Main.java runs shaderPrepare on a thread of its own before a developer run
// asked for it and shows its progress in the shader screen; the run starts when it returns,
// whatever it returns (a program that is not linked here links in play, and app.cpp logs each
// such link). This file is Android's glue: JNI, the progress and stops Main.java reads and asks,
// and the EGL of Android - the default display, a GLES 3.2 context on a 16x16 pbuffer.
#include <EGL/egl.h>
#include <jni.h>
#include <stdio.h>

#include <mutex>

#include "pipeline_files.h"
#include "shader_link.h"
#include "shader_prep.h"

namespace {

std::mutex g_mu;                        // held by the running prepare
shader_prep::Progress g_progress;
shader_prep::Stops g_stops;             // shaderStop's (shader_prep.h, "the stops")

EGLDisplay default_display() { return eglGetDisplay(EGL_DEFAULT_DISPLAY); }

EGLContext context32(EGLDisplay display, EGLConfig config, EGLContext share) {
  const EGLint xa[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  return eglCreateContext(display, config, share, xa);
}

}  // namespace

// "<result>\n<why>" (shader_prep::result_name; why empty for current and complete). Blocking:
// Main.java calls it on a thread of its own. `files` is the app's files directory, `romfs` the
// run's RomFS spec, `vertex` the vertex program's path in the RomFS, `version_code` the APK's
// versionCode.
extern "C" JNIEXPORT jstring JNICALL Java_dev_msr_app_Main_shaderPrepare(
    JNIEnv* env, jclass, jstring files, jstring romfs, jstring vertex, jlong version_code,
    jlong id) {
  const char* f = env->GetStringUTFChars(files, nullptr);
  const char* r = env->GetStringUTFChars(romfs, nullptr);
  const char* v = env->GetStringUTFChars(vertex, nullptr);
  static thread_local char result[400];  // tests/app's NewStringUTF keeps the pointer
  {
    std::lock_guard<std::mutex> l(g_mu);
    const shader_prep::Stop stop{&g_stops, int64_t(id)};
#ifdef MSR_VULKAN
    pipeline_files(f);  // the links open the device
#endif
    shader_link::Args a = {};
    a.files = f;
    a.romfs = r;
    a.vertex_path = v;
    a.version_code = int64_t(version_code);
    a.egl = shader_link::Egl{default_display, context32, "GLES 3.2", false};
    a.pairs = true;
    a.seen = nullptr;
    a.nseen = 0;
    const shader_prep::Outcome o = shader_link::prepare(a, &g_progress, &stop);
    snprintf(result, sizeof result, "%s\n%s", shader_prep::result_name(o.result), o.why);
  }
  env->ReleaseStringUTFChars(files, f);
  env->ReleaseStringUTFChars(romfs, r);
  env->ReleaseStringUTFChars(vertex, v);
  return env->NewStringUTF(result);
}

// --ei pipetest (pipeline_files.h), before shaderPrepare and start.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_pipelineTest(JNIEnv*, jclass, jint bits) {
#ifdef MSR_VULKAN
  g_pipeline_test.store(bits);
#else
  (void)bits;
#endif
}

// The running prepare's phase (shader_prep::Phase), and its jobs finished of all (0 before the
// list is made).
extern "C" JNIEXPORT jint JNICALL Java_dev_msr_app_Main_shaderPhase(JNIEnv*, jclass) {
  return jint(g_progress.phase.load());
}
extern "C" JNIEXPORT jint JNICALL Java_dev_msr_app_Main_shaderDone(JNIEnv*, jclass) {
  return jint(g_progress.done.load());
}
extern "C" JNIEXPORT jint JNICALL Java_dev_msr_app_Main_shaderTotal(JNIEnv*, jclass) {
  return jint(g_progress.total.load());
}

// Stops the prepare `id` (and any earlier one) before its next link; it then writes no stamp.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_shaderStop(JNIEnv*, jclass,
                                                                    jlong id) {
  g_stops.ask(int64_t(id));
}
