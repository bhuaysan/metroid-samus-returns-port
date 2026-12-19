// Aiming by motion, the app's sensor thread: one thread of its own, with its own ALooper and
// ASensorEventQueue, takes the gyroscope's events (and the accelerometer's, for motion_core's
// stillness and the gravity) as they come, integrates them (motion_core.h) and writes the new
// angles and the low-passed gravity into the boundary's input sample at each gyro event (input.h,
// input_gyro: under input_core.cpp's lock, with the sample's other words, through
// boundary::write_sample). A thread of its own, not the UI thread or the render thread: no event
// waits behind a frame or a UI event.
//
// The UI thread steers it (motion.h): g_want says run, pause or quit, and an eventfd on the
// thread's looper wakes it to look (ALooper_addFd returns 1 when added, ALooper_pollOnce the ident
// of a ready fd, and a loop of it looks at g_want after every return). Only the thread itself
// touches the looper, the queue and the sensors. While paused it turns the sensors off
// (ASensorEventQueue_disableSensor) and waits; at a resume it turns them on again (enableSensor,
// then setEventRate at the sensor's minimum delay; batching is not asked for, so each event comes
// at once) and re-anchors motion_core's time, so the time paused is no turn. motion_stop() sets
// quit, wakes and joins it: once it returns no write of the thread is in flight, and the thread's
// sensors are off and its queue destroyed.
#include "motion.h"

#include <android/log.h>
#include <android/looper.h>
#include <android/sensor.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "input.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "MSR", __VA_ARGS__)

namespace {

constexpr int kRun = 0, kPause = 1, kQuit = 2;
constexpr int kIdWake = 1, kIdSensors = 2;  // the looper's idents
constexpr const char* kPackage = "dev.msr.app";  // app/AndroidManifest.xml

std::atomic<int> g_want{kRun};
int g_wake = -1;  // the eventfd the UI thread writes to wake the thread
pthread_t g_thread;
bool g_live = false;  // the UI thread's: a thread to join
motion::Config g_cfg;  // written before the thread starts, read by it only

void wake() {
  const uint64_t one = 1;
  while (write(g_wake, &one, sizeof one) < 0 && errno == EINTR) {
  }
}

struct Sensors {
  ASensorEventQueue* queue;
  const ASensor* gyro;
  const ASensor* accel;  // nullptr: none, stillness from the gyro alone
};

void sensors_on(const Sensors& s) {
  const ASensor* const list[] = {s.gyro, s.accel};
  for (const ASensor* sensor : list) {
    if (sensor == nullptr) continue;
    const int min_us = ASensor_getMinDelay(sensor);
    const int on = ASensorEventQueue_enableSensor(s.queue, sensor);
    const int rate = on == 0 && min_us > 0 ? ASensorEventQueue_setEventRate(s.queue, sensor, min_us) : 0;
    LOG("motion: %s on (%s), every %d us (%s)", ASensor_getName(sensor),
        on == 0 ? "ok" : "FAIL enable", min_us, rate == 0 ? "ok" : "FAIL rate");
  }
}

void sensors_off(const Sensors& s) {
  if (s.gyro != nullptr) ASensorEventQueue_disableSensor(s.queue, s.gyro);
  if (s.accel != nullptr) ASensorEventQueue_disableSensor(s.queue, s.accel);
}

int64_t now_ns() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
}

void* motion_thread(void*) {
  // ALOOPER_PREPARE_ALLOW_NON_CALLBACKS: the wake fd and the sensor queue are added without a
  // callback (their ident comes back from ALooper_pollOnce), which a looper accepts only when
  // prepared with this option.
  ALooper* looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
  if (looper == nullptr) {
    LOG("motion: FAIL ALooper_prepare gave no looper: aiming by motion is off, the angles stay 0");
    return nullptr;
  }
  ASensorManager* sm = ASensorManager_getInstanceForPackage(kPackage);
  if (sm == nullptr) {
    LOG("motion: FAIL ASensorManager_getInstanceForPackage gave no sensor manager: aiming by "
        "motion is off, the angles stay 0");
    return nullptr;
  }
  Sensors s = {nullptr, ASensorManager_getDefaultSensor(sm, ASENSOR_TYPE_GYROSCOPE),
               ASensorManager_getDefaultSensor(sm, ASENSOR_TYPE_ACCELEROMETER)};
  if (s.gyro == nullptr) {
    LOG("motion: no gyroscope (no sensor): aiming by motion is off, the angles stay 0");
    return nullptr;
  }
  if (const int r = ALooper_addFd(looper, g_wake, kIdWake, ALOOPER_EVENT_INPUT, nullptr, nullptr);
      r != 1) {
    LOG("motion: FAIL ALooper_addFd of the wake eventfd returned %d: aiming by motion is off, "
        "the angles stay 0",
        r);
    return nullptr;
  }
  s.queue = ASensorManager_createEventQueue(sm, looper, kIdSensors, nullptr, nullptr);
  if (s.queue == nullptr) {
    LOG("motion: FAIL ASensorManager_createEventQueue gave no queue: aiming by motion is off, the "
        "angles stay 0");
    ALooper_removeFd(looper, g_wake);
    return nullptr;
  }
  if (s.accel == nullptr) LOG("motion: no accelerometer: stillness from the gyroscope alone");
  motion::Core core(g_cfg);
  bool on = false;
  // The "motion:" line once a second while the sensors are on (Core::describe): the gyro events a
  // second, the bias, stillness, gravity and the angles.
  int64_t line_ns = 0;
  uint64_t line_events = 0;
  for (;;) {
    const int want = g_want.load();
    if (want == kQuit) break;
    if (want == kRun && !on) {
      sensors_on(s);
      core.reanchor();
      on = true;
      line_ns = now_ns();
      line_events = core.gyro_events();
    } else if (want == kPause && on) {
      sensors_off(s);
      on = false;
      LOG("motion: sensors off (paused)");
    }
    if (on) {
      const int64_t t = now_ns();
      if (t - line_ns >= 1'000'000'000) {
        char text[384];
        core.describe(text, sizeof text,
                      double(core.gyro_events() - line_events) * 1e9 / double(t - line_ns));
        LOG("motion: %s", text);
        line_ns = t;
        line_events = core.gyro_events();
      }
    }
    // While on, at most a second's sleep, so the line comes also when no event does.
    const int id = ALooper_pollOnce(on ? 1000 : -1, nullptr, nullptr, nullptr);
    if (id == kIdWake) {
      uint64_t v;
      while (read(g_wake, &v, sizeof v) < 0 && errno == EINTR) {
      }
    } else if (id == kIdSensors) {
      ASensorEvent ev[16];
      ssize_t n;
      while ((n = ASensorEventQueue_getEvents(s.queue, ev, 16)) > 0) {
        for (ssize_t i = 0; i < n; ++i) {
          if (!on) continue;  // an event queued before the sensors went off
          if (ev[i].type == ASENSOR_TYPE_GYROSCOPE) {
            core.gyro(ev[i].timestamp, ev[i].data);
            int32_t grav[3];
            core.gravity_words(grav);
            input_gyro(core.angle(0), core.angle(1), core.angle(2), grav);
          } else if (ev[i].type == ASENSOR_TYPE_ACCELEROMETER) {
            core.accel(ev[i].timestamp, ev[i].data);
          }
        }
      }
    }
  }
  if (on) sensors_off(s);
  ASensorManager_destroyEventQueue(sm, s.queue);
  ALooper_removeFd(looper, g_wake);
  LOG("motion: the sensor thread ends");
  return nullptr;
}

}  // namespace

void motion_start(const motion::Config& cfg) {
  motion_stop();
  // A run's angles start at 0 (boundary.h, "Motion": a sample the app writes before its sensor
  // runs holds 0), not at the last run's: input_core.cpp's sample outlives the run.
  const int32_t none[3] = {0, 0, 0};   // and no gravity (boundary.h, "Motion")
  input_gyro(0, 0, 0, none);
  if (!cfg.enable) {
    LOG("motion: off: the angles stay 0");
    return;
  }
  g_wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (g_wake < 0) {
    LOG("motion: FAIL no eventfd (errno %d): aiming by motion is off", errno);
    return;
  }
  g_cfg = cfg;
  g_want.store(kRun);
  g_live = pthread_create(&g_thread, nullptr, motion_thread, nullptr) == 0;
  if (!g_live) {
    LOG("motion: FAIL no sensor thread: aiming by motion is off");
    close(g_wake);
    g_wake = -1;
    return;
  }
  LOG("motion: sensor thread started, sensitivity %d %%, invert %u", cfg.sens_pct,
      unsigned(cfg.invert));
}

void motion_pause() {
  if (!g_live) return;
  g_want.store(kPause);
  wake();
}

void motion_resume() {
  if (!g_live) return;
  g_want.store(kRun);
  wake();
}

void motion_stop() {
  if (!g_live) return;
  g_want.store(kQuit);
  wake();
  pthread_join(g_thread, nullptr);
  g_live = false;
  close(g_wake);
  g_wake = -1;
}
