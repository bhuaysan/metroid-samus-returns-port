// A host stand-in for the NDK's <android/log.h>: every line the app logs is kept by
// tests/app/fake_audio.cpp (fake::log_*) and printed to stdout as "log: <line>".
#pragma once

enum { ANDROID_LOG_INFO = 4 };

int __android_log_print(int prio, const char* tag, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));
