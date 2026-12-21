// msr-linux's input on the host (app/linux/evdev.cpp over app/jni/input_core.cpp): the devices'
// roles by their capabilities (the RG DS Plus's seven devices), then fake
// devices - pipes of struct input_event records - read by the reader thread into a boundary
// control page: the joypad's buttons and d-pad as Android maps them, a packet applied only at
// its SYN_REPORT, a record split over two writes, the stick as the circle pad, the bottom touch
// in and off the drawn image, the lid (SLEEP for the game, the buttons released, the main loop's
// flag), the home key, SYN_DROPPED on a device without EVIOCG* (released), and a device that
// disappears (named, what it held released, the others go on). Usage: t_linux_evdev; prints
// "PASS linux_evdev" last.
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "app_core.h"
#include "evdev.h"
#include "input.h"
#include "menu.h"

namespace {
std::mutex g_log_mu;
std::vector<std::string> g_log;
int g_fail = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++g_fail;
  }
}
bool logged(const char* part) {
  std::lock_guard<std::mutex> l(g_log_mu);
  for (const std::string& s : g_log)
    if (s.find(part) != std::string::npos) return true;
  return false;
}
}  // namespace

void app_log(const char* fmt, ...) {
  char line[1024];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  std::lock_guard<std::mutex> l(g_log_mu);
  g_log.push_back(line);
  printf("log: %s\n", line);
}
// The core's two calls the input half makes (app.cpp): counted here.
int g_counter = 0, g_state = 0;
void state_want(uint32_t kind) { g_state = int(kind); }
// The core's menu (app.cpp), as far as the input half sees it: the menu key opens and closes it,
// its keys are kept in order.
std::atomic<bool> g_menu{false};
std::mutex g_menu_mu;
std::vector<int> g_menu_keys;
namespace core {
void counter() { ++g_counter; }
bool menu_toggle() {
  g_menu.store(!g_menu.load());
  return g_menu.load();
}
bool menu_showing() { return g_menu.load(); }
void menu_key(int key) {
  std::lock_guard<std::mutex> l(g_menu_mu);
  g_menu_keys.push_back(key);
}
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

// A fake device: the reader reads p[0], the test writes p[1].
int fake(evdev::Reader& r, const char* name, const evdev::Caps& caps, int role) {
  int p[2];
  if (pipe2(p, O_CLOEXEC) != 0) return -1;
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  check(r.add(p[0], name, caps, role, 1024, 768), "a fake device added");
  return p[1];
}
}  // namespace

int main() {
  // --- The roles of the RG DS Plus's devices. ---
  {
    evdev::Caps joy;
    for (int c : {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2,
                  BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR, BTN_DPAD_UP,
                  BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT})
      joy.set_key(c);
    joy.set_abs(ABS_X, 0, 4095, 2048);
    joy.set_abs(ABS_Y, 0, 4095, 2048);
    check(evdev::classify(joy, "retrogame_joypad", "/sys/devices/platform/rocknix-singleadc-joypad",
                          "fe5e0000.i2c") == evdev::kJoypad,
          "retrogame_joypad is the joypad");
    evdev::Caps ts;
    ts.set_prop(INPUT_PROP_DIRECT);
    ts.set_key(BTN_TOUCH);
    ts.set_abs(ABS_X, 0, 1023, 0);
    ts.set_abs(ABS_Y, 0, 767, 0);
    ts.set_abs(ABS_MT_POSITION_X, 0, 1023, 0);
    const char* bottom = "/sys/devices/platform/fe5e0000.i2c/i2c-5/5-0014/input/input1/event1";
    const char* top = "/sys/devices/platform/fe5c0000.i2c/i2c-4/4-0014/input/input2/event2";
    check(evdev::classify(ts, "Goodix Capacitive TouchScreen", bottom, "fe5e0000.i2c") ==
              evdev::kTouch,
          "the touchscreen at fe5e0000.i2c is the bottom touchscreen");
    check(evdev::classify(ts, "Goodix Capacitive TouchScreen", top, "fe5e0000.i2c") == evdev::kNone,
          "a touchscreen at another path is not used");
    evdev::Caps hall;
    hall.set_sw(SW_LID);
    check(evdev::classify(hall, "gpio-keys-hall", "/x", "fe5e0000.i2c") == evdev::kLid,
          "gpio-keys-hall is the lid");
    evdev::Caps back;
    back.set_key(BTN_Z);
    check(evdev::classify(back, "adc-keys-back", "/x", "fe5e0000.i2c") == evdev::kHome,
          "adc-keys-back (BTN_Z) is the home key");
    evdev::Caps vol;
    vol.set_key(KEY_VOLUMEDOWN);
    vol.set_key(KEY_VOLUMEUP);
    check(evdev::classify(vol, "gpio-keys-volume", "/x", "fe5e0000.i2c") == evdev::kNone,
          "the volume keys are left to BananaOS");
    evdev::Caps pwr;
    pwr.set_key(KEY_POWER);
    check(evdev::classify(pwr, "rk805 pwrkey", "/x", "fe5e0000.i2c") == evdev::kNone,
          "the power key is not used");
    evdev::Caps hp;
    hp.set_sw(SW_HEADPHONE_INSERT);
    check(evdev::classify(hp, "rk817_hp Headphones", "/x", "fe5e0000.i2c") == evdev::kNone,
          "the headphone jack is not used");
  }

  // --- Fake devices into a control page. ---
  g_c = static_cast<boundary::Control*>(aligned_alloc(4096, sizeof(boundary::Control)));
  memset(static_cast<void*>(g_c), 0, sizeof(boundary::Control));
  input_attach(g_c);
  // The ship layout's bottom image: 320x240 at 2x, centred on the 1024x768 panel.
  input_place(192, 144, 640, 480, 320);

  evdev::Reader r;
  evdev::Caps joy;
  joy.set_key(BTN_SOUTH);
  joy.set_abs(ABS_X, 0, 4096, 2048);
  joy.set_abs(ABS_Y, 0, 4096, 2048);
  joy.set_abs(ABS_HAT0X, -1, 1, 0);
  joy.set_abs(ABS_HAT0Y, -1, 1, 0);
  evdev::Caps ts;
  // The touchscreen's last touch was at x 512, y 300 (EVIOCGABS's values when it is opened).
  ts.set_abs(ABS_X, 0, 1023, 512);
  ts.set_abs(ABS_Y, 0, 767, 300);
  evdev::Caps none;
  const int j = fake(r, "joypad", joy, evdev::kJoypad);
  const int t = fake(r, "touch", ts, evdev::kTouch);
  const int l = fake(r, "lid", none, evdev::kLid);
  const int h = fake(r, "home", none, evdev::kHome);
  check(r.lid() == 0 && r.home_since() == 0, "lid open, no home key down at the start");
  check(r.start(), "the reader starts");

  // Buttons: applied at SYN_REPORT only.
  send(j, EV_KEY, BTN_EAST, 1);
  settle();
  check(sample().pad == 0, "a key before its SYN_REPORT is not applied");
  syn(j);
  check(until([] { return sample().pad == 0x001; }), "BTN_EAST (the labelled A) is the 3DS A");
  send(j, EV_KEY, BTN_EAST, 2);  // a repeat changes nothing
  send(j, EV_KEY, BTN_NORTH, 1);
  send(j, EV_KEY, BTN_TL, 1);
  send(j, EV_KEY, BTN_DPAD_UP, 1);
  syn(j);
  check(until([] { return sample().pad == (0x001 | 0x400 | 0x200 | 0x040); }),
        "BTN_NORTH X, BTN_TL L, BTN_DPAD_UP up, A still held");
  send(j, EV_KEY, BTN_EAST, 0);
  send(j, EV_KEY, BTN_NORTH, 0);
  send(j, EV_KEY, BTN_TL, 0);
  send(j, EV_KEY, BTN_DPAD_UP, 0);
  // The Plus's four labelled buttons: A BTN_EAST, B BTN_SOUTH, X BTN_NORTH, Y BTN_WEST.
  check(evdev::pad_bit(BTN_EAST) == 0x001 && evdev::pad_bit(BTN_SOUTH) == 0x002 &&
            evdev::pad_bit(BTN_NORTH) == 0x400 && evdev::pad_bit(BTN_WEST) == 0x800,
        "the labelled A, B, X, Y are the 3DS A, B, X, Y");
  send(j, EV_KEY, BTN_TR2, 1);  // no 3DS button
  syn(j);
  check(until([] { return sample().pad == 0; }), "all released; BTN_TR2 (ZR) is no 3DS button");
  // The menu key (BTN_MODE, the RG DS Plus's key with Anbernic's mark): its press opens the menu,
  // and what the game held is released for it.
  send(j, EV_KEY, BTN_EAST, 1);
  syn(j);
  check(until([] { return sample().pad == 0x001; }), "A held before the menu");
  send(j, EV_KEY, BTN_MODE, 1);
  syn(j);
  check(until([] { return g_menu.load() && sample().pad == 0; }),
        "BTN_MODE opens the menu; the held A is released for the game");
  send(j, EV_KEY, BTN_MODE, 0);
  send(j, EV_KEY, BTN_EAST, 0);
  syn(j);
  // Under the menu the pad's presses are the menu's keys and the game gets none.
  send(j, EV_KEY, BTN_DPAD_DOWN, 1);
  syn(j);
  send(j, EV_KEY, BTN_DPAD_DOWN, 0);
  send(j, EV_KEY, BTN_EAST, 1);
  syn(j);
  check(until([] {
          std::lock_guard<std::mutex> lk(g_menu_mu);
          return g_menu_keys == std::vector<int>{menu::kKeyDown, menu::kKeyAccept};
        }) && sample().pad == 0 && g_menu.load(),
        "under the menu: down and A are its keys, a release is none, the game's pad stays 0");
  // The core closes the menu itself ("Resume") while A is still down: A stays up for the game
  // until it is released; another button is the game's at once.
  g_menu.store(false);
  send(j, EV_KEY, BTN_NORTH, 1);
  syn(j);
  check(until([] { return sample().pad == 0x400; }), "the menu closed: X is the game's, the held A is not");
  send(j, EV_KEY, BTN_EAST, 0);
  syn(j);
  send(j, EV_KEY, BTN_EAST, 1);
  syn(j);
  check(until([] { return sample().pad == 0x401; }), "A released and pressed again is the game's");
  send(j, EV_KEY, BTN_EAST, 0);
  send(j, EV_KEY, BTN_NORTH, 0);
  syn(j);
  check(until([] { return sample().pad == 0; }), "all released after the menu");
  // The hat as the d-pad; a record split over two writes.
  {
    struct input_event e{};
    e.type = EV_ABS, e.code = ABS_HAT0X, e.value = -1;
    const char* b = reinterpret_cast<const char*>(&e);
    (void)!write(j, b, 5);
    settle();
    (void)!write(j, b + 5, sizeof e - 5);
    syn(j);
    check(until([] { return sample().pad == 0x020; }), "HAT0X -1 is LEFT (a split record)");
    send(j, EV_ABS, ABS_HAT0X, 0);
    send(j, EV_ABS, ABS_HAT0Y, 1);
    syn(j);
    check(until([] { return sample().pad == 0x080; }), "HAT0Y +1 is DOWN");
    send(j, EV_ABS, ABS_HAT0Y, 0);
    syn(j);
  }
  // The stick: full right is cpad (+156, 0); up is Y positive; the centre 0.
  send(j, EV_ABS, ABS_X, 4096);
  syn(j);
  check(until([] { return sample().cpad == boundary::cpad_word(boundary::kCpadMax, 0); }),
        "the stick full right is the circle pad's +X edge");
  send(j, EV_ABS, ABS_X, 2048);
  send(j, EV_ABS, ABS_Y, 0);
  syn(j);
  check(until([] { return sample().cpad == boundary::cpad_word(0, boundary::kCpadMax); }),
        "the stick full up is the circle pad's +Y");
  send(j, EV_ABS, ABS_Y, 2048);
  syn(j);
  check(until([] { return sample().cpad == 0; }), "the stick centred");
  // The stick clicks: L3 alone is the mark (at its release), R3 the counter.
  send(j, EV_KEY, BTN_THUMBL, 1);
  syn(j);
  send(j, EV_KEY, BTN_THUMBL, 0);
  syn(j);
  check(until([] { return boundary::load_mark(*g_c) == 1; }), "L3 is a mark for the guest");
  send(j, EV_KEY, BTN_THUMBR, 1);
  syn(j);
  send(j, EV_KEY, BTN_THUMBR, 0);
  syn(j);
  check(until([] { return g_counter == 1; }), "R3 is the counter's key");

  // Touch: (512, 384) on the panel is the image's middle pixel (160, 120); off the image none.
  // The first touch at the x the device held already: the kernel sends no ABS_X for it.
  send(t, EV_KEY, BTN_TOUCH, 1);
  send(t, EV_ABS, ABS_Y, 384);
  syn(t);
  check(until([] {
          const boundary::Input in = sample();
          return in.touch_down == 1 && in.touch_xy == (160u | 120u << 16);
        }),
        "a touch at the panel's middle is the bottom screen's (160, 120), x the device's held value");
  send(t, EV_ABS, ABS_X, 831);  // the image's last column: 192 + 639
  syn(t);
  check(until([] { return sample().touch_xy == (319u | 120u << 16); }),
        "the image's right column is x 319");
  send(t, EV_ABS, ABS_X, 100);  // left of the image
  syn(t);
  check(until([] { return sample().touch_down == 0 && sample().touch_xy == 0; }),
        "a finger off the image is no touch");
  send(t, EV_ABS, ABS_X, 192);
  send(t, EV_ABS, ABS_Y, 144);
  syn(t);
  check(until([] { return sample().touch_down == 1 && sample().touch_xy == 0; }),
        "the image's top-left panel pixel is (0, 0)");
  send(t, EV_KEY, BTN_TOUCH, 0);
  syn(t);
  check(until([] { return sample().touch_down == 0; }), "the finger lifted");

  // SYN_DROPPED on a device without EVIOCG*: the held button released, the packet ignored.
  send(j, EV_KEY, BTN_EAST, 1);
  syn(j);
  check(until([] { return sample().pad == 0x001; }), "A held before the overrun");
  send(j, EV_SYN, SYN_DROPPED, 0);
  send(j, EV_KEY, BTN_WEST, 1);  // in the dropped packet: ignored
  syn(j);
  check(until([] { return sample().pad == 0; }) && logged("cannot be read"),
        "SYN_DROPPED: the state not readable, released; the dropped packet ignored");

  // The lid: closed is SLEEP for the game, the buttons released, the main loop's flag.
  send(j, EV_KEY, BTN_EAST, 1);
  syn(j);
  check(until([] { return sample().pad == 0x001; }), "A held before the lid closes");
  send(l, EV_SW, SW_LID, 1);
  syn(l);
  check(until([&r] { return r.lid() == 1; }), "the lid closed is seen by the main loop");
  check((boundary::load_event(*g_c) & 0xFF) == boundary::kEventSleep, "the game is told SLEEP");
  check(sample().pad == 0 && logged("input: lid closed: the buttons and the stick released"),
        "the buttons released as the lid closes");
  send(l, EV_SW, SW_LID, 0);
  syn(l);
  check(until([&r] { return r.lid() == 0; }), "the lid open again");
  send(j, EV_KEY, BTN_EAST, 0);
  syn(j);

  // The home key ends the run only when held (evdev::kHomeHoldNs): the reader dates the press, the
  // main loop asks home_held(now). The hold is checked on synthetic clocks, not by waiting.
  const int64_t hold = evdev::kHomeHoldNs;
  check(hold == 1500000000, "the hold is 1.5 s");
  // A short press and release: nothing is held, at any later time.
  send(h, EV_KEY, BTN_Z, 1);
  syn(h);
  check(until([&r] { return r.home_since() != 0; }), "the home key's press is dated");
  const int64_t p1 = r.home_since();
  check(!r.home_held(p1 + hold - 1) && r.home_held(p1 + hold), "held at 1.5 s, not before");
  send(h, EV_KEY, BTN_Z, 0);
  syn(h);
  check(until([&r] { return r.home_since() == 0; }), "the release clears the press");
  check(!r.home_held(p1 + 10 * hold), "a released key never counts as held, however late");
  // Press, release, press: the hold counts from the second press; repeats do not restart it.
  send(h, EV_KEY, BTN_Z, 1);
  syn(h);
  check(until([&r] { return r.home_since() != 0; }), "the second press is dated");
  const int64_t p2 = r.home_since();
  check(p2 > p1, "the hold is measured from the second press");
  check(!r.home_held(p2 + hold - 1) && r.home_held(p2 + hold), "held 1.5 s after the second press");
  send(h, EV_KEY, BTN_Z, 2);
  syn(h);
  settle();
  check(r.home_since() == p2, "a key repeat does not restart the hold");
  // The lid closes while it is held: no hold, even after the lid opens; a press with the lid
  // closed is not counted.
  send(l, EV_SW, SW_LID, 1);
  syn(l);
  check(until([&r] { return r.lid() == 1 && r.home_since() == 0; }),
        "the lid closed clears a held key");
  send(h, EV_KEY, BTN_Z, 1);
  syn(h);
  settle();
  check(r.home_since() == 0, "a press while the lid is closed is not counted");
  send(l, EV_SW, SW_LID, 0);
  syn(l);
  check(until([&r] { return r.lid() == 0; }) && !r.home_held(p2 + 100 * hold),
        "no hold after the lid opens");
  send(h, EV_KEY, BTN_Z, 0);
  syn(h);
  // An overrun (SYN_DROPPED) may lose the release: the key is not held on.
  send(h, EV_KEY, BTN_Z, 1);
  syn(h);
  check(until([&r] { return r.home_since() != 0; }), "pressed again");
  send(h, EV_SYN, SYN_DROPPED, 0);
  syn(h);
  check(until([&r] { return r.home_since() == 0; }), "SYN_DROPPED clears the held key");

  // A device that disappears: named, what it held released, the others go on.
  send(j, EV_KEY, BTN_SOUTH, 1);
  send(j, EV_ABS, ABS_X, 4096);
  syn(j);
  check(until([] { return sample().pad == 0x002 && sample().cpad != 0; }), "B and the stick held");
  close(j);
  check(until([] { return sample().pad == 0 && sample().cpad == 0; }) &&
            logged("evdev: joypad (joypad) gone (end of file)"),
        "the joypad gone: named, its button and stick released");
  send(t, EV_KEY, BTN_TOUCH, 1);
  send(t, EV_ABS, ABS_X, 512);
  send(t, EV_ABS, ABS_Y, 384);
  syn(t);
  check(until([] { return sample().touch_down == 1; }), "the touchscreen goes on");
  send(t, EV_KEY, BTN_TOUCH, 1);
  close(t);
  check(until([] { return sample().touch_down == 0; }), "the touchscreen gone: the touch ends");
  close(l);
  check(until([&r] { return r.lid() == -1; }), "the lid gone: no lid");
  // The home device disappears while its key is down: no hold, no end.
  send(h, EV_KEY, BTN_Z, 1);
  syn(h);
  check(until([&r] { return r.home_since() != 0; }), "the home key down again");
  close(h);
  check(until([&r] { return r.home_since() == 0; }) && !r.home_held(r.monotonic_ns() + 100 * hold),
        "the home device gone while held: no hold");

  r.stop();
  input_attach(nullptr);
  free(g_c);
  if (g_fail != 0) {
    printf("FAIL linux_evdev: %d checks\n", g_fail);
    return 1;
  }
  printf("PASS linux_evdev\n");
  return 0;
}
