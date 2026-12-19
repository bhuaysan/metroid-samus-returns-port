// msr-linux's input (app/linux/evdev.cpp over app/jni/input_core.cpp), the edges
// t_linux_evdev leaves open: SELECT+L3+R3 pressed in one packet loads (the packet's pad is
// applied before its clicks, so the chord sees SELECT held), a touchscreen whose range is not the
// panel's maps its last value onto the panel's last pixel (the range's width is max - min + 1), the
// lid opened tells the game nothing (SLEEP only as it closes), a d-pad held by the hat is released
// when the joypad goes, and a finger lifted and put down again at the same point is a touch again.
// Fake devices are pipes of struct input_event records, read by the reader thread into a boundary
// control page. Usage: t_linux_evdev_edges; prints "PASS linux_evdev_edges" last.
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "app_core.h"
#include "evdev.h"
#include "input.h"

namespace {
int g_fail = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++g_fail;
  }
}
}  // namespace

void app_log(const char* fmt, ...) {
  char line[1024];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  printf("log: %s\n", line);
}
// The core's two calls the input half makes (app.cpp): the last savestate request kept.
std::atomic<uint32_t> g_state{0};
void state_want(uint32_t kind) { g_state.store(kind); }
namespace core {
void counter() {}
bool menu_toggle() { return false; }
bool menu_showing() { return false; }
void menu_key(int) {}
}  // namespace core

namespace {
boundary::Control* g_c = nullptr;

boundary::Input sample() {
  boundary::Input in;
  check(boundary::read_input(*g_c, &in), "a whole sample read");
  return in;
}
// Waits up to 2 s for `ok`.
template <class F>
bool until(F ok) {
  const struct timespec t = {0, 2000000};
  for (int i = 0; i < 1000; ++i) {
    if (ok()) return true;
    nanosleep(&t, nullptr);
  }
  return ok();
}
void settle() {
  const struct timespec t = {0, 50000000};
  nanosleep(&t, nullptr);
}
void send(int fd, int type, int code, int value) {
  struct input_event e{};
  e.type = uint16_t(type), e.code = uint16_t(code), e.value = value;
  (void)!write(fd, &e, sizeof e);
}
void syn(int fd) { send(fd, EV_SYN, SYN_REPORT, 0); }

// A fake device on a 1024x768 bottom panel: the reader reads p[0], the test writes p[1].
int fake(evdev::Reader& r, const char* name, const evdev::Caps& caps, int role) {
  int p[2];
  if (pipe2(p, O_CLOEXEC) != 0) return -1;
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  check(r.add(p[0], name, caps, role, 1024, 768), "a fake device added");
  return p[1];
}
}  // namespace

int main() {
  g_c = static_cast<boundary::Control*>(aligned_alloc(4096, sizeof(boundary::Control)));
  memset(static_cast<void*>(g_c), 0, sizeof(boundary::Control));
  input_attach(g_c);
  // The bottom image over the whole panel: 320x240 drawn at 1024x768.
  input_place(0, 0, 1024, 768, 320);

  evdev::Reader r;
  evdev::Caps joy;
  joy.set_key(BTN_SOUTH);
  joy.set_abs(ABS_X, -1800, 1800, 0);
  joy.set_abs(ABS_Y, -1800, 1800, 0);
  joy.set_abs(ABS_HAT0X, -1, 1, 0);
  joy.set_abs(ABS_HAT0Y, -1, 1, 0);
  evdev::Caps ts;  // a touchscreen four times finer than the panel
  ts.set_abs(ABS_X, 0, 4095, 0);
  ts.set_abs(ABS_Y, 0, 3071, 0);
  evdev::Caps none;
  const int j = fake(r, "joypad", joy, evdev::kJoypad);
  const int t = fake(r, "touch", ts, evdev::kTouch);
  const int l = fake(r, "lid", none, evdev::kLid);
  check(r.start(), "the reader starts");

  // SELECT, L3 and R3 in one packet: the load's chord (chord.h), never the save's.
  send(j, EV_KEY, BTN_SELECT, 1);
  send(j, EV_KEY, BTN_THUMBL, 1);
  send(j, EV_KEY, BTN_THUMBR, 1);
  syn(j);
  check(until([] { return g_state.load() != 0; }) && g_state.load() == boundary::kStateLoad,
        "SELECT+L3+R3 in one packet is the load, not a save");
  send(j, EV_KEY, BTN_SELECT, 0);
  send(j, EV_KEY, BTN_THUMBL, 0);
  send(j, EV_KEY, BTN_THUMBR, 0);
  syn(j);
  check(until([] { return sample().pad == 0; }), "the chord released");

  // The touchscreen's last value is the panel's last pixel, the image's last one (319, 239).
  send(t, EV_KEY, BTN_TOUCH, 1);
  send(t, EV_ABS, ABS_X, 4095);
  send(t, EV_ABS, ABS_Y, 3071);
  syn(t);
  check(until([] {
          const boundary::Input in = sample();
          return in.touch_down == 1 && in.touch_xy == (319u | 239u << 16);
        }),
        "the touchscreen's last x and y are the image's last pixel (range width max - min + 1)");
  // Lifted, then down again at the same point: a touch again.
  send(t, EV_KEY, BTN_TOUCH, 0);
  syn(t);
  check(until([] { return sample().touch_down == 0; }), "the finger lifted");
  send(t, EV_KEY, BTN_TOUCH, 1);
  syn(t);
  check(until([] { return sample().touch_down == 1 && sample().touch_xy == (319u | 239u << 16); }),
        "a finger put down again where it was lifted is a touch");
  send(t, EV_KEY, BTN_TOUCH, 0);
  syn(t);
  check(until([] { return sample().touch_down == 0; }), "the finger lifted again");

  // The lid: SLEEP as it closes, nothing for the game as it opens.
  send(l, EV_SW, SW_LID, 1);
  syn(l);
  check(until([&r] { return r.lid() == 1; }), "the lid closed");
  const uint32_t slept = boundary::load_event(*g_c);
  check((slept & 0xFF) == boundary::kEventSleep, "the game is told SLEEP as the lid closes");
  send(l, EV_SW, SW_LID, 0);
  syn(l);
  check(until([&r] { return r.lid() == 0; }), "the lid open");
  settle();
  check(boundary::load_event(*g_c) == slept, "the lid opened tells the game no new event");

  // A d-pad held by the hat when the joypad goes: released.
  send(j, EV_ABS, ABS_HAT0X, -1);
  syn(j);
  check(until([] { return sample().pad == 0x020; }), "the hat holds LEFT");
  close(j);
  check(until([] { return sample().pad == 0; }), "the joypad gone: the hat's LEFT released");

  r.stop();
  close(t);
  close(l);
  input_attach(nullptr);
  free(g_c);
  if (g_fail != 0) {
    printf("FAIL linux_evdev_edges: %d checks\n", g_fail);
    return 1;
  }
  printf("PASS linux_evdev_edges\n");
  return 0;
}
