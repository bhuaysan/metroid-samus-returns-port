// A host stand-in for the NDK's <aaudio/AAudio.h>: only the names app/jni/audio.cpp uses, so that
// audio.cpp compiles on the host unchanged and its stream's life can be tested
// (tests/app/fake_audio.cpp implements them; tests/app/fake.h steers them). ASSUMPTION: the names
// and argument lists below match the NDK's <aaudio/AAudio.h>; flips if the NDK header disagrees.
// The numeric values of the constants are this fake's own, not the NDK's - audio.cpp only ever
// uses them by name.
#pragma once

#include <stdint.h>

typedef int32_t aaudio_result_t;
typedef int32_t aaudio_direction_t;
typedef int32_t aaudio_sharing_mode_t;
typedef int32_t aaudio_format_t;
typedef int32_t aaudio_performance_mode_t;
typedef int32_t aaudio_usage_t;
typedef int32_t aaudio_data_callback_result_t;
typedef int32_t aaudio_stream_state_t;

enum {
  AAUDIO_OK = 0,
  AAUDIO_ERROR_DISCONNECTED = -1001,  // the fake's values
  AAUDIO_ERROR_INTERNAL = -1002,
  AAUDIO_ERROR_INVALID_STATE = -1003,
};
enum { AAUDIO_DIRECTION_OUTPUT = 1 };
enum { AAUDIO_SHARING_MODE_EXCLUSIVE = 1, AAUDIO_SHARING_MODE_SHARED = 2 };
enum { AAUDIO_FORMAT_PCM_I16 = 1 };
enum { AAUDIO_PERFORMANCE_MODE_LOW_LATENCY = 1 };
enum { AAUDIO_USAGE_GAME = 1 };
enum { AAUDIO_CALLBACK_RESULT_CONTINUE = 0, AAUDIO_CALLBACK_RESULT_STOP = 1 };
enum {
  AAUDIO_STREAM_STATE_UNINITIALIZED = 0,
  AAUDIO_STREAM_STATE_STARTED = 1,
  AAUDIO_STREAM_STATE_PAUSING = 2,
  AAUDIO_STREAM_STATE_PAUSED = 3,
  AAUDIO_STREAM_STATE_CLOSED = 4,
};

typedef struct AAudioStreamStruct AAudioStream;
typedef struct AAudioStreamBuilderStruct AAudioStreamBuilder;

typedef aaudio_data_callback_result_t (*AAudioStream_dataCallback)(AAudioStream* stream,
                                                                   void* userData,
                                                                   void* audioData,
                                                                   int32_t numFrames);
typedef void (*AAudioStream_errorCallback)(AAudioStream* stream, void* userData,
                                           aaudio_result_t error);

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** builder);
const char* AAudio_convertResultToText(aaudio_result_t result);
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder* b, aaudio_direction_t direction);
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder* b, aaudio_sharing_mode_t mode);
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder* b, aaudio_format_t format);
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder* b, int32_t channelCount);
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder* b, int32_t sampleRate);
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder* b, aaudio_performance_mode_t mode);
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder* b, aaudio_usage_t usage);
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, AAudioStream_dataCallback callback,
                                         void* userData);
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder* b,
                                          AAudioStream_errorCallback callback, void* userData);
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** stream);
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* b);
aaudio_result_t AAudioStream_requestStart(AAudioStream* s);
aaudio_result_t AAudioStream_requestStop(AAudioStream* s);
aaudio_result_t AAudioStream_requestPause(AAudioStream* s);
aaudio_result_t AAudioStream_requestFlush(AAudioStream* s);
aaudio_result_t AAudioStream_waitForStateChange(AAudioStream* s, aaudio_stream_state_t inputState,
                                                aaudio_stream_state_t* nextState,
                                                int64_t timeoutNanoseconds);
aaudio_result_t AAudioStream_close(AAudioStream* s);
int32_t AAudioStream_getSampleRate(AAudioStream* s);
aaudio_format_t AAudioStream_getFormat(AAudioStream* s);
int32_t AAudioStream_getChannelCount(AAudioStream* s);
aaudio_sharing_mode_t AAudioStream_getSharingMode(AAudioStream* s);
aaudio_performance_mode_t AAudioStream_getPerformanceMode(AAudioStream* s);
int32_t AAudioStream_getFramesPerBurst(AAudioStream* s);
int32_t AAudioStream_getBufferSizeInFrames(AAudioStream* s);
int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream* s);
int32_t AAudioStream_getXRunCount(AAudioStream* s);
