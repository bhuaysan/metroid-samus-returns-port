// A host stand-in for <jni.h>: the types the JNI glue names and the JNIEnv calls it makes.
// A jstring here is the C string itself, so a test can pass text straight through.
#pragma once

#include <stdint.h>

typedef int32_t jint;
typedef int64_t jlong;
typedef float jfloat;
typedef uint8_t jboolean;
typedef struct _jobject* jobject;
typedef jobject jclass;
typedef struct _jstring* jstring;

#define JNIEXPORT __attribute__((visibility("default")))
#define JNICALL

struct _JNIEnv {
  const char* GetStringUTFChars(jstring s, jboolean*) { return reinterpret_cast<const char*>(s); }
  void ReleaseStringUTFChars(jstring, const char*) {}
// The text itself, as above; valid while the app keeps it.
  jstring NewStringUTF(const char* s) { return reinterpret_cast<jstring>(const_cast<char*>(s)); }
};
typedef _JNIEnv JNIEnv;
