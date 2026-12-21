// The stand-ins for liblog and AAudio (tests/app/fake.h). Streams are never freed, so a pointer a
// test holds stays valid; one recursive lock covers the registry and every callback the fake
// makes, so a callback never runs while the stream is being closed - the error callback may start
// a thread that closes the stream, which then waits for the callback to return.
// ASSUMPTION: AAudio calls no data callback concurrently with AAudioStream_close, and calls none
// after it returns except an error callback already in flight; flips if a device does otherwise.
#include <atomic>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <mutex>

#include "fake.h"

struct AAudioStreamStruct {
  AAudioStream_dataCallback data = nullptr;
  AAudioStream_errorCallback error = nullptr;
  void* error_user = nullptr;
  bool started = false, closed = false;
};
struct AAudioStreamBuilderStruct {
  AAudioStream_dataCallback data = nullptr;
  AAudioStream_errorCallback error = nullptr;
  void* error_user = nullptr;
};

namespace {

std::recursive_mutex g_lock;
constexpr int kMaxLines = 4096, kMaxStreams = 64;
char* g_lines[kMaxLines];
int g_nlines = 0;
AAudioStream g_streams[kMaxStreams];
int g_nstreams = 0, g_fail_opens = 0, g_after_close = 0, g_pauses = 0, g_flushes = 0;
void (*g_start_hook)(AAudioStream*) = nullptr;
void (*g_open_hook)(int) = nullptr;
// Every open, in order: the stream and the error callback and userData it was opened with (a
// reused slot's earlier opens keep theirs). With g_reuse an open takes the slot of the stream
// closed last, as an allocator may give a freed stream's address to the next one.
struct Opened {
  AAudioStream* stream;
  AAudioStream_errorCallback error;
  void* user;
};
Opened g_opened[kMaxStreams];
int g_nopened = 0, g_last_closed = -1;
bool g_reuse = false;

void sleep_ms(int ms) {
  struct timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
  nanosleep(&t, nullptr);
}

}  // namespace

int __android_log_print(int, const char*, const char* fmt, ...) {
  char buf[2048];
  va_list a;
  va_start(a, fmt);
  vsnprintf(buf, sizeof buf, fmt, a);
  va_end(a);
  std::lock_guard<std::recursive_mutex> l(g_lock);
  printf("log: %s\n", buf);
  fflush(stdout);
  if (g_nlines < kMaxLines) g_lines[g_nlines++] = strdup(buf);
  return 1;
}

namespace fake {

int log_count() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return g_nlines;
}
const char* log_line(int i) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return i >= 0 && i < g_nlines ? g_lines[i] : nullptr;
}
const char* log_wait(const char* prefix, int ms, int from, int* at) {
  for (int waited = 0;; waited += 5) {
    {
      std::lock_guard<std::recursive_mutex> l(g_lock);
      for (int i = from; i < g_nlines; ++i)
        if (strncmp(g_lines[i], prefix, strlen(prefix)) == 0) {
          if (at != nullptr) *at = i;
          return g_lines[i];
        }
    }
    if (waited >= ms) return nullptr;
    sleep_ms(5);
  }
}
int log_lines(const char* prefix) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  int n = 0;
  for (int i = 0; i < g_nlines; ++i) n += strncmp(g_lines[i], prefix, strlen(prefix)) == 0;
  return n;
}

int streams_open() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  int n = 0;
  for (int i = 0; i < g_nstreams; ++i) n += !g_streams[i].closed;
  return n;
}
int streams_running() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  int n = 0;
  for (int i = 0; i < g_nstreams; ++i) n += !g_streams[i].closed && g_streams[i].started;
  return n;
}
int streams_opened() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return g_nopened;
}
AAudioStream* stream_last() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return g_nopened > 0 ? g_opened[g_nopened - 1].stream : nullptr;
}
AAudioStream* stream_at(int n) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return n >= 0 && n < g_nopened ? g_opened[n].stream : nullptr;
}
bool stream_closed(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return s->closed;
}
void fail_opens(int n) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  g_fail_opens = n;
}
bool fire_error(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed) {
    ++g_after_close;
    return false;
  }
  if (s->error != nullptr) s->error(s, s->error_user, AAUDIO_ERROR_DISCONNECTED);
  return true;
}
void fire_error_late(int n) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (n >= 0 && n < g_nopened && g_opened[n].error != nullptr)
    g_opened[n].error(g_opened[n].stream, g_opened[n].user, AAUDIO_ERROR_DISCONNECTED);
}
void reuse_closed(bool reuse) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  g_reuse = reuse;
}
void on_open(void (*hook)(int n)) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  g_open_hook = hook;
}
void on_start(void (*hook)(AAudioStream*)) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  g_start_hook = hook;
}
bool pull(AAudioStream* s, int16_t* out, int32_t frames) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed) ++g_after_close;
  if (s->closed || !s->started || s->data == nullptr) return false;
  s->data(s, nullptr, out, frames);
  return true;
}
int pauses() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return g_pauses;
}
int flushes() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return g_flushes;
}
int calls_after_close() {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  return g_after_close;
}

}  // namespace fake

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** builder) {
  *builder = new AAudioStreamBuilder;
  return AAUDIO_OK;
}
const char* AAudio_convertResultToText(aaudio_result_t r) {
  return r == AAUDIO_OK ? "AAUDIO_OK" : "AAUDIO_ERROR (fake)";
}
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, aaudio_direction_t) {}
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, aaudio_sharing_mode_t) {}
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, aaudio_format_t) {}
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, aaudio_performance_mode_t) {}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, aaudio_usage_t) {}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, AAudioStream_dataCallback c, void*) {
  b->data = c;
}
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder* b, AAudioStream_errorCallback c,
                                          void* user) {
  b->error = c;
  b->error_user = user;
}
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** stream) {
  // The hook runs outside the lock, so that a test may hold the opener here (sleep) while other
  // threads call the fake.
  void (*hook)(int) = nullptr;
  int n = 0;
  {
    std::lock_guard<std::recursive_mutex> l(g_lock);
    hook = g_open_hook, n = g_nstreams;
  }
  if (hook != nullptr) hook(n);
  std::lock_guard<std::recursive_mutex> l(g_lock);
  *stream = nullptr;
  if (g_fail_opens > 0) {
    --g_fail_opens;
    return AAUDIO_ERROR_INTERNAL;
  }
  if (g_nopened == kMaxStreams || (g_nstreams == kMaxStreams && !g_reuse)) return AAUDIO_ERROR_INTERNAL;
  AAudioStream* s = nullptr;
  if (g_reuse && g_last_closed >= 0) {
    s = &g_streams[g_last_closed];
    *s = AAudioStreamStruct();
    g_last_closed = -1;
  } else {
    s = &g_streams[g_nstreams++];
  }
  g_opened[g_nopened++] = {s, b->error, b->error_user};
  s->data = b->data;
  s->error = b->error;
  s->error_user = b->error_user;
  *stream = s;
  return AAUDIO_OK;
}
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* b) {
  delete b;
  return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStart(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed) return AAUDIO_ERROR_INTERNAL;
  s->started = true;
  if (g_start_hook != nullptr) g_start_hook(s);
  return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStop(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed) ++g_after_close;  // a call on a closed stream counts as one too
  s->started = false;
  return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestPause(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed) return AAUDIO_ERROR_INTERNAL;
  s->started = false;
  ++g_pauses;
  return AAUDIO_OK;
}
// A flush is refused unless the stream is paused: ASSUMPTION: AAudioStream_requestFlush() works
// only if the stream is OPEN, PAUSED, STOPPED or FLUSHED; flips if a started stream accepts one.
// The fake's pause is at once, so a wait for the state after PAUSING finds PAUSED.
aaudio_result_t AAudioStream_requestFlush(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed || s->started) return AAUDIO_ERROR_INVALID_STATE;
  ++g_flushes;
  return AAUDIO_OK;
}
aaudio_result_t AAudioStream_waitForStateChange(AAudioStream* s, aaudio_stream_state_t,
                                                aaudio_stream_state_t* next, int64_t) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  *next = s->closed ? AAUDIO_STREAM_STATE_CLOSED
          : s->started ? AAUDIO_STREAM_STATE_STARTED : AAUDIO_STREAM_STATE_PAUSED;
  return AAUDIO_OK;
}
aaudio_result_t AAudioStream_close(AAudioStream* s) {
  std::lock_guard<std::recursive_mutex> l(g_lock);
  if (s->closed) ++g_after_close;
  g_last_closed = int(s - g_streams);
  s->closed = true;
  s->started = false;
  return AAUDIO_OK;
}
int32_t AAudioStream_getSampleRate(AAudioStream*) { return 48000; }
aaudio_format_t AAudioStream_getFormat(AAudioStream*) { return AAUDIO_FORMAT_PCM_I16; }
int32_t AAudioStream_getChannelCount(AAudioStream*) { return 2; }
aaudio_sharing_mode_t AAudioStream_getSharingMode(AAudioStream*) { return AAUDIO_SHARING_MODE_SHARED; }
aaudio_performance_mode_t AAudioStream_getPerformanceMode(AAudioStream*) {
  return AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
}
int32_t AAudioStream_getFramesPerBurst(AAudioStream*) { return 960; }
int32_t AAudioStream_getBufferSizeInFrames(AAudioStream*) { return 1920; }
int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream*) { return 3840; }
// fake::callback_delay_us: the data callback calls this first, so a delay here is the callback's
// time.
std::atomic<int> g_callback_delay_us{0};
int32_t AAudioStream_getXRunCount(AAudioStream*) {
  if (const int us = g_callback_delay_us.load(); us > 0) {
    struct timespec t = {0, long(us) * 1000L};
    nanosleep(&t, nullptr);
  }
  return 0;
}
namespace fake {
void callback_delay_us(int us) { g_callback_delay_us.store(us); }
}  // namespace fake
