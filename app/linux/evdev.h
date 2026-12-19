// msr-linux's input: the RG DS's controls under BananaOS read from the kernel's evdev devices by
// one reader thread - msr-linux's input thread of app/jni/input.h - and handed to the app's
// portable input half (app/jni/input_core.cpp), which maps them as on Android and writes the
// boundary's input block.
//
// The devices are found by their capabilities, not by a fixed /dev/input/eventN (classify): the
// joypad (BananaOS: "retrogame_joypad"), the bottom panel's touchscreen (the touchscreen whose
// sysfs path holds `touch_path`, BananaOS's BANANADS_TOUCH default "fe5e0000.i2c"), the lid
// switch ("gpio-keys-hall") and the home key ("adc-keys-back" on the RG DS Plus). The volume keys
// ("gpio-keys-volume"), the power key and the headphone jack are not opened: they are left to
// BananaOS. No device is grabbed (EVIOCGRAB): what else reads it still sees its events.
#ifndef APP_LINUX_EVDEV_H
#define APP_LINUX_EVDEV_H

#include <linux/input.h>
#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <thread>

namespace evdev {

// The home key ends the run only when it is held; a short press does nothing, so a short press
// loses no unsaved progress. 1.5 s is the choice for "held".
constexpr int64_t kHomeHoldNs = 1500000000;

enum Role : int { kNone, kJoypad, kTouch, kLid, kHome };
const char* role_name(int role);

// What a device reports, as its EVIOCGBIT, EVIOCGPROP and EVIOCGABS ioctls give it.
struct Caps {
  uint8_t key[KEY_CNT / 8 + 1] = {};
  uint8_t abs[ABS_CNT / 8 + 1] = {};
  uint8_t sw[SW_CNT / 8 + 1] = {};
  uint8_t prop[INPUT_PROP_CNT / 8 + 1] = {};
  struct input_absinfo absinfo[ABS_CNT] = {};  // for each axis in abs
  bool has_key(int c) const { return c >= 0 && c < KEY_CNT && (key[c / 8] >> (c % 8) & 1) != 0; }
  bool has_abs(int c) const { return c >= 0 && c < ABS_CNT && (abs[c / 8] >> (c % 8) & 1) != 0; }
  bool has_sw(int c) const { return c >= 0 && c < SW_CNT && (sw[c / 8] >> (c % 8) & 1) != 0; }
  bool has_prop(int c) const {
    return c >= 0 && c < INPUT_PROP_CNT && (prop[c / 8] >> (c % 8) & 1) != 0;
  }
  void set_key(int c) { key[c / 8] = uint8_t(key[c / 8] | 1 << (c % 8)); }
  void set_abs(int c, int min, int max, int value) {
    abs[c / 8] = uint8_t(abs[c / 8] | 1 << (c % 8));
    absinfo[c].minimum = min;
    absinfo[c].maximum = max;
    absinfo[c].value = value;
  }
  void set_sw(int c) { sw[c / 8] = uint8_t(sw[c / 8] | 1 << (c % 8)); }
  void set_prop(int c) { prop[c / 8] = uint8_t(prop[c / 8] | 1 << (c % 8)); }
};

// The device's role by its capabilities; `path` is its sysfs path (realpath of
// /sys/class/input/eventN), `touch_path` the part of it that names the bottom touchscreen.
//   joypad  a gamepad's south button (BTN_SOUTH, "BTN_A")
//   touch   a direct (INPUT_PROP_DIRECT) device with BTN_TOUCH, ABS_X and ABS_Y whose path holds
//           touch_path; another touchscreen (the top panel's: the 3DS top screen takes no
//           touch) is kNone
//   lid     the lid switch (SW_LID)
//   home    the home key: KEY_HOMEPAGE, KEY_HOME or KEY_BACK, or a device named "adc-keys..."
//           (BananaOS's "adc-keys-back"), on a device that is none of the above; any key of it
//           is the home key
// `name` is the device's name (EVIOCGNAME).
int classify(const Caps& caps, const char* name, const char* path, const char* touch_path);

// One device's events turned into the input half's calls (input.h, namespace input), and the lid
// and home for the main loop (Reader). Pure apart from those calls: the host test feeds it events.
// The evdev protocol sends a device's changes as a packet that ends with SYN_REPORT; each packet
// is applied whole at its SYN_REPORT, so a touch's x and y and a stick's two axes move together.
// SYN_DROPPED (the kernel's buffer overran) drops the packet until the next SYN_REPORT and releases
// what the device held: the later events rebuild it (a button held through the overrun is up
// until it is pressed again).
struct Mapper {
  int role = kNone;
  // The joypad's stick and hat ranges, the touchscreen's x and y ranges (Caps::absinfo).
  struct input_absinfo stick_x{}, stick_y{}, touch_x{}, touch_y{};
  // The bottom panel's size in pixels (the touch's surface: the panel's whole mode, kms::Panel).
  int panel_w = 0, panel_h = 0;

  // The packet being collected, and what the device held at the last SYN_REPORT.
  uint32_t keys = 0, hat = 0;  // PAD bits from buttons and the d-pad's keys; from the hat axes
  int hat_x = 0, hat_y = 0;
  int sx = 0, sy = 0;          // the stick's raw axes
  bool sx_seen = false, sy_seen = false;
  int tx = 0, ty = 0;
  bool touching = false;
  bool dropping = false;
  bool verbose = false;        // a log line for each event (--input-log, --input-check)
  bool resync = false;         // a SYN_DROPPED's packet ended: the reader reads the state again
  // Applied at the last SYN_REPORT (what the input half was told).
  uint32_t sent_pad = 0;
  bool sent_touch = false;
  float sent_sx = 0, sent_sy = 0;
  int sent_tx = -1, sent_ty = -1;
  bool thumb_down[2] = {false, false};
  bool thumb_now[2] = {false, false};
  // The menu key (BTN_MODE, the RG DS Plus's key with Anbernic's mark).
  bool mode_down = false, mode_now = false;

  // Lid and home, for the main loop (atomics: the reader writes, the main loop reads).
  std::atomic<int>* lid = nullptr;   // 1 closed, 0 open
  // When the home key went down (CLOCK_MONOTONIC ns), 0 while it is up: the main loop ends the
  // run when the key has been down for kHomeHoldNs (Reader::home_held).
  std::atomic<int64_t>* home = nullptr;
  // The event timestamps are CLOCK_MONOTONIC (EVIOCSCLOCKID succeeded): the press is dated by its
  // event; otherwise by the clock when the reader reads it.
  bool mono_ts = false;

  void configure(const Caps& caps, int panel_width, int panel_height);
  void event(const struct input_event& e);
  // The device is gone: what it held is released (its role's).
  void gone();

 private:
  void sync();
  void release();
};

// The 3DS PAD bit of a joypad key code, as Android's key layout of the same joypad maps it; 0 for
// a key the 3DS has no button for.
uint32_t pad_bit(int code);
// An axis value of `a` as -1..1 (the range's middle 0), Android's joystick axis range.
float axis(const struct input_absinfo& a, int value);

// The reader: the devices it opened, read by one thread with poll(). A device whose read fails
// (ENODEV: unplugged) or ends is named, released and dropped; the others go on.
class Reader {
 public:
  static constexpr int kMaxDevices = 8;
  // Opens every /dev/input/event* (or `dir`/event*) with a role; logs each one found or left.
  // `touch_path` as classify; the panel size is the touch's surface. Returns the count opened.
  int open_all(const char* dir, const char* touch_path, int panel_w, int panel_h);
  // A device already open (the host test's pipe): `fd` is taken and read as `caps` says.
  bool add(int fd, const char* name, const Caps& caps, int role, int panel_w, int panel_h);
  // The reader thread. stop() ends it and closes every device.
  bool start();
  void stop();
  int count() const { return n_; }
  // Every event of every device logged as it arrives (before start()).
  void set_verbose(bool on) {
    for (int i = 0; i < n_; ++i) dev_[i].map.verbose = on;
  }
  ~Reader() { stop(); }

  // For the main loop: the lid (1 closed, 0 open, -1 no lid switch) and the home key.
  int lid() const { return lid_.load(); }
  // When the home key went down (CLOCK_MONOTONIC ns), 0 while it is up. Cleared when the device
  // goes, when its events overrun (SYN_DROPPED) and when the lid closes: a key whose release
  // cannot be seen never counts as held.
  int64_t home_since() const { return home_since_.load(); }
  // The key has been down for kHomeHoldNs at `now_ns` (CLOCK_MONOTONIC). No event arrives while it
  // is held, so the main loop asks again at each of its polls.
  bool home_held(int64_t now_ns) const {
    const int64_t s = home_since_.load();
    return s != 0 && now_ns - s >= kHomeHoldNs;
  }
  static int64_t monotonic_ns();

 private:
  void run();
  struct Device {
    int fd = -1;
    char name[80] = {};
    Mapper map;
    unsigned char buf[sizeof(struct input_event) * 64];
    size_t have = 0;  // bytes of a partial event kept from the last read
  };
  Device dev_[kMaxDevices];
  int n_ = 0;
  int wake_[2] = {-1, -1};
  std::thread thread_;
  bool running_ = false;
  std::atomic<int> lid_{-1};
  std::atomic<int64_t> home_since_{0};
};

}  // namespace evdev

#endif  // APP_LINUX_EVDEV_H
