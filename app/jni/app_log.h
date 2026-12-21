// The app's log line: the portable core (app.cpp) logs through app_log, which the platform
// defines - on Android the glue hands each line to liblog with the platform's tag. One line per
// call, without a trailing newline, formatted as printf does.
#ifndef APP_JNI_APP_LOG_H
#define APP_JNI_APP_LOG_H

void app_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

#define LOG(...) app_log(__VA_ARGS__)

#endif  // APP_JNI_APP_LOG_H
