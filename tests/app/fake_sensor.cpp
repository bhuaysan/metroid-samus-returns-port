// The sensor and looper stand-ins (tests/app/fake/android/sensor.h, looper.h):
// one gyroscope (min delay 5000 us) and one accelerometer (10000 us), either removable; one event
// queue at a time, whose events the test pushes (fake::sensor_push) and which reach the queue
// only while that sensor is enabled - as a disabled sensor reports nothing. The queue's eventfd is
// on its looper, readable while events wait; a thread's looper polls its fds with poll(2).
#include <android/looper.h>
#include <android/sensor.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <deque>
#include <mutex>

#include "fake.h"

struct ASensor {
  int type;
  const char* name;
  int min_us;
};
struct ASensorManager {
  int unused;
};
struct ASensorEventQueue {
  int efd;
  std::deque<ASensorEvent> events;
};
struct ALooper {
  int n = 0;
  int fd[8], ident[8];
  bool non_callbacks = false; // prepared with ALOOPER_PREPARE_ALLOW_NON_CALLBACKS
};

namespace {
std::mutex g_mu; // everything below
ASensor g_gyro = {ASENSOR_TYPE_GYROSCOPE, "fake gyro", 5000};
ASensor g_accel = {ASENSOR_TYPE_ACCELEROMETER, "fake accel", 10000};
ASensorManager g_manager;
bool g_present[2] = {true, true}; // gyro, accel
bool g_enabled[2] = {false, false};
int g_rate[2] = {0, 0};
int g_enables = 0, g_queues = 0, g_misuse = 0;
ASensorEventQueue* g_queue = nullptr;
std::atomic<int> g_stall_ms{0};
thread_local ALooper t_looper;
thread_local bool t_prepared = false;

int slot(const ASensor* s) { return s == &g_gyro ? 0 : s == &g_accel ? 1 : -1; }
} // namespace

// ASSUMPTION: a thread's existing looper is returned as it is, and a new one takes the options;
// flips if the NDK's ALooper_prepare does otherwise.
ALooper* ALooper_prepare(int opts) {
  if (!t_prepared) t_looper.non_callbacks = (opts & ALOOPER_PREPARE_ALLOW_NON_CALLBACKS) != 0;
  t_prepared = true;
  return &t_looper;
}

// ASSUMPTION: ALooper_addFd returns 1 when added and -1 on an error, and a NULL callback only on
// a looper prepared with ALOOPER_PREPARE_ALLOW_NON_CALLBACKS; flips if the NDK header disagrees.
// The fake takes no callbacks at all.
int ALooper_addFd(ALooper* l, int fd, int ident, int, ALooper_callbackFunc cb, void*) {
  if (l == nullptr || fd < 0 || ident < 0 || cb != nullptr || !l->non_callbacks || l->n == 8)
    return -1;
  l->fd[l->n] = fd, l->ident[l->n] = ident, ++l->n;
  return 1;
}

int ALooper_removeFd(ALooper* l, int fd) {
  for (int i = 0; i < l->n; ++i)
    if (l->fd[i] == fd) {
      l->fd[i] = l->fd[l->n - 1], l->ident[i] = l->ident[l->n - 1], --l->n;
      return 1;
    }
  return 0;
}

int ALooper_pollOnce(int timeout, int* out_fd, int*, void**) {
  if (!t_prepared) return ALOOPER_POLL_ERROR;
  pollfd p[8];
  for (int i = 0; i < t_looper.n; ++i) p[i] = {t_looper.fd[i], POLLIN, 0};
  const int r = poll(p, nfds_t(t_looper.n), timeout);
  if (r <= 0) return r == 0 ? ALOOPER_POLL_TIMEOUT : ALOOPER_POLL_ERROR;
  for (int i = 0; i < t_looper.n; ++i)
    if (p[i].revents & POLLIN) {
      if (out_fd != nullptr) *out_fd = p[i].fd;
      return t_looper.ident[i];
    }
  return ALOOPER_POLL_ERROR;
}

ASensorManager* ASensorManager_getInstanceForPackage(const char*) { return &g_manager; }

ASensor const* ASensorManager_getDefaultSensor(ASensorManager*, int type) {
  std::lock_guard<std::mutex> l(g_mu);
  if (type == ASENSOR_TYPE_GYROSCOPE && g_present[0]) return &g_gyro;
  if (type == ASENSOR_TYPE_ACCELEROMETER && g_present[1]) return &g_accel;
  return nullptr;
}

ASensorEventQueue* ASensorManager_createEventQueue(ASensorManager*, ALooper* looper, int ident,
                                                   ALooper_callbackFunc cb, void* data) {
  std::lock_guard<std::mutex> l(g_mu);
  if (g_queue != nullptr) ++g_misuse; // the fake has one queue at a time
  ASensorEventQueue* q = new ASensorEventQueue;
  q->efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
// ASSUMPTION: a queue its looper does not take (a NULL callback on a looper without
// ALOOPER_PREPARE_ALLOW_NON_CALLBACKS) is no queue; flips if the NDK returns one that never wakes.
  if (ALooper_addFd(looper, q->efd, ident, ALOOPER_EVENT_INPUT, cb, data) != 1) {
    close(q->efd);
    delete q;
    return nullptr;
  }
  g_queue = q;
  ++g_queues;
  return q;
}

int ASensorManager_destroyEventQueue(ASensorManager*, ASensorEventQueue* q) {
  std::lock_guard<std::mutex> l(g_mu);
  if (q != g_queue) {
    ++g_misuse;
    return -1;
  }
  if (g_enabled[0] || g_enabled[1]) ++g_misuse; // the thread turns its sensors off first
  ALooper_removeFd(&t_looper, q->efd);
  close(q->efd);
  delete q;
  g_queue = nullptr;
  --g_queues;
  return 0;
}

int ASensorEventQueue_enableSensor(ASensorEventQueue* q, ASensor const* s) {
  std::lock_guard<std::mutex> l(g_mu);
  const int i = slot(s);
  if (q != g_queue || i < 0) return -1;
  g_enabled[i] = true;
  ++g_enables;
  return 0;
}

int ASensorEventQueue_disableSensor(ASensorEventQueue* q, ASensor const* s) {
  std::lock_guard<std::mutex> l(g_mu);
  const int i = slot(s);
  if (q != g_queue || i < 0) return -1;
  g_enabled[i] = false;
  g_rate[i] = 0;
  return 0;
}

int ASensorEventQueue_setEventRate(ASensorEventQueue* q, ASensor const* s, int32_t us) {
  std::lock_guard<std::mutex> l(g_mu);
  const int i = slot(s);
// After enableSensor, and never below the minimum delay.
  if (q != g_queue || i < 0 || !g_enabled[i] || us < s->min_us) {
    ++g_misuse;
    return -1;
  }
  g_rate[i] = us;
  return 0;
}

ssize_t ASensorEventQueue_getEvents(ASensorEventQueue* q, ASensorEvent* ev, size_t count) {
// A slow sensor HAL - the next call takes this long (fake::sensor_stall).
  if (const int ms = g_stall_ms.exchange(0); ms > 0) {
    const timespec t = {ms / 1000, long(ms % 1000) * 1000000L};
    nanosleep(&t, nullptr);
  }
  std::lock_guard<std::mutex> l(g_mu);
  if (q != g_queue) return -1;
  size_t n = 0;
  while (n < count && !q->events.empty()) ev[n++] = q->events.front(), q->events.pop_front();
  if (q->events.empty()) {
    uint64_t v;
    (void)!read(q->efd, &v, sizeof v); // nothing waits: not readable until the next push
  }
  return ssize_t(n);
}

const char* ASensor_getName(ASensor const* s) { return s->name; }
int ASensor_getMinDelay(ASensor const* s) { return s->min_us; }

namespace fake {

void sensors_present(bool gyro, bool accel) {
  std::lock_guard<std::mutex> l(g_mu);
  g_present[0] = gyro, g_present[1] = accel;
}

bool sensor_push(int type, int64_t t_ns, float x, float y, float z) {
  std::lock_guard<std::mutex> l(g_mu);
  const int i = type == ASENSOR_TYPE_GYROSCOPE ? 0 : type == ASENSOR_TYPE_ACCELEROMETER ? 1 : -1;
  if (g_queue == nullptr || i < 0 || !g_enabled[i]) return false;
  ASensorEvent e = {};
  e.version = int32_t(sizeof e), e.type = type, e.timestamp = t_ns;
  e.data[0] = x, e.data[1] = y, e.data[2] = z;
  g_queue->events.push_back(e);
  const uint64_t one = 1;
  (void)!write(g_queue->efd, &one, sizeof one);
  return true;
}

bool sensor_enabled(int type) {
  std::lock_guard<std::mutex> l(g_mu);
  return g_enabled[type == ASENSOR_TYPE_GYROSCOPE ? 0 : 1];
}

bool sensor_wait_enabled(int type, bool on, int ms) {
  const int i = type == ASENSOR_TYPE_GYROSCOPE ? 0 : 1;
  for (int n = 0; n <= ms; ++n) {
    {
      std::lock_guard<std::mutex> l(g_mu);
      // enableSensor and setEventRate are separate calls; a sensor is on once both ran.
      if (g_enabled[i] == on && (!on || g_rate[i] > 0)) return true;
    }
    const timespec t = {0, 1000000};
    nanosleep(&t, nullptr);
  }
  return false;
}

int sensor_rate_us(int type) {
  std::lock_guard<std::mutex> l(g_mu);
  return g_rate[type == ASENSOR_TYPE_GYROSCOPE ? 0 : 1];
}

int sensor_enables() {
  std::lock_guard<std::mutex> l(g_mu);
  return g_enables;
}

int sensor_queues_live() {
  std::lock_guard<std::mutex> l(g_mu);
  return g_queues;
}

void sensor_stall(int ms) { g_stall_ms.store(ms); }

int sensor_misuse() {
  std::lock_guard<std::mutex> l(g_mu);
  return g_misuse;
}

} // namespace fake
