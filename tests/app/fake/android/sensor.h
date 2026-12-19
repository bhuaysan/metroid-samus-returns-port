// A host stand-in for the NDK's <android/sensor.h>: the calls, types and constants the sensor
// seam uses; tests/app/fake_sensor.cpp implements them for the test's pushed events.
// ASSUMPTION: the names and values match the NDK header (ASENSOR_TYPE_ACCELEROMETER 1,
// ASENSOR_TYPE_GYROSCOPE 4; an event's rates in data[0..2], its time in ns in timestamp); flips if
// the NDK header disagrees.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <android/looper.h>

enum { ASENSOR_TYPE_ACCELEROMETER = 1, ASENSOR_TYPE_GYROSCOPE = 4 };

typedef struct ASensorEvent {
  int32_t version;
  int32_t sensor;
  int32_t type;
  int32_t reserved0;
  int64_t timestamp;
  union {
    float data[16];
  };
  uint32_t flags;
  int32_t reserved1[3];
} ASensorEvent;

struct ASensorManager;
typedef struct ASensorManager ASensorManager;
struct ASensorEventQueue;
typedef struct ASensorEventQueue ASensorEventQueue;
struct ASensor;
typedef struct ASensor ASensor;

ASensorManager* ASensorManager_getInstanceForPackage(const char* packageName);
ASensor const* ASensorManager_getDefaultSensor(ASensorManager* manager, int type);
ASensorEventQueue* ASensorManager_createEventQueue(ASensorManager* manager, ALooper* looper,
                                                   int ident, ALooper_callbackFunc callback,
                                                   void* data);
int ASensorManager_destroyEventQueue(ASensorManager* manager, ASensorEventQueue* queue);
int ASensorEventQueue_enableSensor(ASensorEventQueue* queue, ASensor const* sensor);
int ASensorEventQueue_disableSensor(ASensorEventQueue* queue, ASensor const* sensor);
int ASensorEventQueue_setEventRate(ASensorEventQueue* queue, ASensor const* sensor, int32_t usec);
ssize_t ASensorEventQueue_getEvents(ASensorEventQueue* queue, ASensorEvent* events, size_t count);
const char* ASensor_getName(ASensor const* sensor);
int ASensor_getMinDelay(ASensor const* sensor);
