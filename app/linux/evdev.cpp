// msr-linux's input from evdev (evdev.h). The protocol is the kernel's: struct input_event
// records read from /dev/input/eventN, a device's changes as a packet ended by SYN_REPORT, a key's
// value 1 pressed, 0 released, 2 a repeat, SYN_DROPPED ignores events up to the next SYN_REPORT
// and queries the device's current state; a gamepad's buttons and d-pad as BTN_SOUTH ... and
// BTN_DPAD_* or ABS_HAT0X/Y.
#include "evdev.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "app_log.h"
#include "input.h"

namespace evdev {

const char* role_name(int role) {
  switch (role) {
    case kJoypad: return "joypad";
    case kTouch: return "bottom touchscreen";
    case kLid: return "lid";
    case kHome: return "home key";
    default: return "none";
  }
}

int classify(const Caps& c, const char* name, const char* path, const char* touch_path) {
  if (c.has_key(BTN_SOUTH)) return kJoypad;
  if (c.has_prop(INPUT_PROP_DIRECT) && c.has_key(BTN_TOUCH) && c.has_abs(ABS_X) &&
      c.has_abs(ABS_Y))
    return touch_path != nullptr && touch_path[0] != '\0' && path != nullptr &&
                   strstr(path, touch_path) != nullptr
               ? kTouch
               : kNone;
  if (c.has_sw(SW_LID)) return kLid;
  if (c.has_key(KEY_HOMEPAGE) || c.has_key(KEY_HOME) || c.has_key(KEY_BACK)) return kHome;
  // The RG DS's home key under BananaOS is "adc-keys-back", a device of the adc-keys driver whose
  // key is not one of the standard home codes: such a device is the home key, whatever code it
  // sends.
  if (name != nullptr && strncmp(name, "adc-keys", 8) == 0) return kHome;
  return kNone;
}

// The joypad's key codes as Android maps them on the RG DS (the device's key layout gives 304
// BUTTON_A, 305 BUTTON_B, 307 BUTTON_X, 308 BUTTON_Y, 310/311 L1/R1, 314 SELECT, 315 START; each
// face button to the 3DS button of its name). The d-pad's keys (BTN_DPAD_*) serve a joypad that
// reports its d-pad as buttons rather than the hat. L2/R2, C and Z have no 3DS button and are not
// mapped, as on Android. MODE (316) is the menu key, not a 3DS button either (Mapper::event):
// on the RG DS Plus it is the key with Anbernic's mark beside the home key.
uint32_t pad_bit(int code) {
  switch (code) {
    // The RG DS Plus's retrogame_joypad sends its labelled buttons as: A BTN_EAST, B BTN_SOUTH,
    // X BTN_NORTH, Y BTN_WEST. So only A and B are exchanged against the kernel's names (BTN_A
    // is BTN_SOUTH, BTN_B BTN_EAST); X and Y are the kernel's BTN_X and BTN_Y.
    // ASSUMPTION: other joypads are not mapped here; flips if msr-linux must take one.
    case BTN_EAST: return 1u << 0;     // A
    case BTN_SOUTH: return 1u << 1;    // B
    case BTN_SELECT: return 1u << 2;   // SELECT
    case BTN_START: return 1u << 3;    // START
    case BTN_DPAD_RIGHT: return 1u << 4;
    case BTN_DPAD_LEFT: return 1u << 5;
    case BTN_DPAD_UP: return 1u << 6;
    case BTN_DPAD_DOWN: return 1u << 7;
    case BTN_TR: return 1u << 8;       // R
    case BTN_TL: return 1u << 9;       // L
    case BTN_NORTH: return 1u << 10;   // X
    case BTN_WEST: return 1u << 11;    // Y
    default: return 0;
  }
}

// Android's joystick axes run -1..1 over the device's range (stick_cpad takes that range,
// input.h). An empty range is centred.
float axis(const struct input_absinfo& a, int v) {
  const double span = double(a.maximum) - double(a.minimum);
  if (span <= 0) return 0.0f;
  double f = (double(v) - double(a.minimum)) * 2.0 / span - 1.0;
  f = f < -1.0 ? -1.0 : f > 1.0 ? 1.0 : f;
  return float(f);
}

void Mapper::configure(const Caps& caps, int panel_width, int panel_height) {
  stick_x = caps.absinfo[ABS_X];
  stick_y = caps.absinfo[ABS_Y];
  touch_x = caps.absinfo[ABS_X];
  touch_y = caps.absinfo[ABS_Y];
  // Each axis starts at the value the device holds now (EVIOCGABS's value): the kernel sends an
  // axis only when it changes, so a touch at the x of the last one sends no ABS_X.
  sx = stick_x.value, sy = stick_y.value;
  tx = touch_x.value, ty = touch_y.value;
  hat_x = caps.absinfo[ABS_HAT0X].value, hat_y = caps.absinfo[ABS_HAT0Y].value;
  panel_w = panel_width;
  panel_h = panel_height;
}

// The d-pad from the hat axes: -1 left/up, +1 right/down.
static uint32_t hat_bits(int x, int y) {
  return (x > 0 ? 1u << 4 : 0) | (x < 0 ? 1u << 5 : 0) | (y < 0 ? 1u << 6 : 0) |
         (y > 0 ? 1u << 7 : 0);
}

void Mapper::event(const struct input_event& e) {
  if (verbose && e.type != EV_SYN)
    LOG("evdev: %s: type %u code %u value %d", role_name(role), unsigned(e.type), unsigned(e.code),
        int(e.value));
  if (e.type == EV_SYN) {
    if (e.code == SYN_DROPPED) {
      dropping = true;
      if (role == kHome && home != nullptr) home->store(0);  // a release may be lost
      LOG("evdev: %s: events dropped (SYN_DROPPED): the packet is ignored, the device's state "
          "read again",
          role_name(role));
    } else if (e.code == SYN_REPORT) {
      if (dropping) {
        dropping = false;
        resync = true;  // the reader reads the state (EVIOCG*), or releases it
      } else {
        sync();
      }
    }
    return;
  }
  if (dropping) return;
  switch (role) {
    case kJoypad:
      if (e.type == EV_KEY && e.value != 2) {
        const bool down = e.value != 0;
        if (e.code == BTN_THUMBL || e.code == BTN_THUMBR) {
          thumb_now[e.code == BTN_THUMBR ? 1 : 0] = down;
        } else if (e.code == BTN_MODE) {
          mode_now = down;
        } else if (const uint32_t b = pad_bit(e.code)) {
          keys = down ? keys | b : keys & ~b;
        }
      } else if (e.type == EV_ABS) {
        if (e.code == ABS_X) sx = e.value;
        else if (e.code == ABS_Y) sy = e.value;
        else if (e.code == ABS_HAT0X) hat_x = e.value;
        else if (e.code == ABS_HAT0Y) hat_y = e.value;
      }
      break;
    case kTouch:
      if (e.type == EV_KEY && e.code == BTN_TOUCH) touching = e.value != 0;
      else if (e.type == EV_ABS && e.code == ABS_X) tx = e.value;
      else if (e.type == EV_ABS && e.code == ABS_Y) ty = e.value;
      break;
    case kLid:
      if (e.type == EV_SW && e.code == SW_LID && lid != nullptr) {
        const int closed = e.value != 0 ? 1 : 0;
        if (lid->load() != closed) {
          // The buttons stop reaching the game while the lid is closed (the run pauses, main.cpp):
          // released here, on the input thread that owns them, as Android does when its window
          // loses the focus (input::lost); the game is told SLEEP, as Android's onPause tells it
          // when the screen goes off (Main.java).
          if (closed) {
            input::lost("lid closed");
            input::system_event(boundary::kEventSleep);
          }
          if (closed && home != nullptr) home->store(0);  // a held key does not end the paused run
          LOG("evdev: lid %s", closed ? "closed" : "opened");
          lid->store(closed);
        }
      }
      break;
    case kHome:
      // Any key of the home device; value 2 is the key's repeat, not a new press. A press while
      // the lid is closed (the run is paused) is not counted.
      if (e.type == EV_KEY && home != nullptr && e.value != 2) {
        if (e.value == 0) {
          if (home->exchange(0) != 0) LOG("evdev: home key released");
        } else if (home->load() == 0 && (lid == nullptr || lid->load() != 1)) {
          const int64_t t = mono_ts && (e.time.tv_sec != 0 || e.time.tv_usec != 0)
                                ? int64_t(e.time.tv_sec) * 1000000000 + int64_t(e.time.tv_usec) * 1000
                                : Reader::monotonic_ns();
          LOG("evdev: home key pressed");
          home->store(t);
        }
      }
      break;
    default:
      break;
  }
}

void Mapper::sync() {
  if (role == kJoypad) {
    // The menu key first: a press that opens the menu takes the packet's buttons with it.
    if (mode_now != mode_down) {
      mode_down = mode_now;
      input::menu_button(mode_down);
    }
    hat = hat_bits(hat_x, hat_y);
    const uint32_t pad = keys | hat;
    if (pad != sent_pad) {
      sent_pad = pad;
      input::pad(pad);
    }
    for (int i = 0; i < 2; ++i) {
      if (thumb_now[i] != thumb_down[i]) {
        thumb_down[i] = thumb_now[i];
        input::thumb(i, thumb_down[i]);
      }
    }
    const float x = axis(stick_x, sx), y = axis(stick_y, sy);
    if (x != sent_sx || y != sent_sy) {
      sent_sx = x, sent_sy = y;
      input::stick(x, y);
    }
  } else if (role == kTouch) {
    // The touchscreen's range spans the bottom panel's mode: x left to right, y top to bottom.
    // ASSUMPTION: the kernel reports the touch in the panel's scanout orientation over its whole
    // mode (the driver applies the device tree's swap and inversion); flips if a touch at the
    // panel's top-left corner logs a point far from (0, 0) ("input: touch down at ...").
    if (!touching) {
      if (sent_touch) {
        sent_touch = false;
        input::touch(false, 0, 0);
      }
      return;
    }
    if (sent_touch && tx == sent_tx && ty == sent_ty) return;
    sent_touch = true, sent_tx = tx, sent_ty = ty;
    const double wx = double(touch_x.maximum) - touch_x.minimum + 1;
    const double wy = double(touch_y.maximum) - touch_y.minimum + 1;
    const float px = wx > 0 ? float((double(tx) - touch_x.minimum) * panel_w / wx) : -1.0f;
    const float py = wy > 0 ? float((double(ty) - touch_y.minimum) * panel_h / wy) : -1.0f;
    input::touch(true, px, py);
  }
}

void Mapper::release() {
  if (role == kJoypad) {
    keys = 0, hat_x = hat_y = 0, thumb_now[0] = thumb_now[1] = false, mode_now = false;
    sx = int((int64_t(stick_x.minimum) + stick_x.maximum) / 2);
    sy = int((int64_t(stick_y.minimum) + stick_y.maximum) / 2);
  } else if (role == kTouch) {
    touching = false;
  }
  sync();
}

void Mapper::gone() {
  dropping = false;
  if (role == kHome && home != nullptr) home->store(0);
  release();
}

namespace {
// The device's state read again after SYN_DROPPED (the kernel's advice), applied as one packet;
// a device that answers no EVIOCG* (the host test's pipe) is released instead.
void read_state(int fd, Mapper& m) {
  uint8_t keys[KEY_CNT / 8 + 1] = {}, sw[SW_CNT / 8 + 1] = {};
  auto bit = [](const uint8_t* b, int c) { return (b[c / 8] >> (c % 8) & 1) != 0; };
  bool ok = true;
  if (m.role == kJoypad || m.role == kTouch) ok = ioctl(fd, EVIOCGKEY(sizeof keys), keys) >= 0;
  if (ok && m.role == kJoypad) {
    m.keys = 0;
    for (int c = 0; c < KEY_CNT; ++c)
      if (bit(keys, c)) m.keys |= pad_bit(c);
    m.thumb_now[0] = bit(keys, BTN_THUMBL);
    m.thumb_now[1] = bit(keys, BTN_THUMBR);
    m.mode_now = bit(keys, BTN_MODE);
    const int axes[4] = {ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y};
    int* to[4] = {&m.sx, &m.sy, &m.hat_x, &m.hat_y};
    for (int i = 0; i < 4; ++i) {
      struct input_absinfo a{};
      if (ioctl(fd, EVIOCGABS(axes[i]), &a) >= 0) *to[i] = a.value;
    }
  } else if (ok && m.role == kTouch) {
    m.touching = bit(keys, BTN_TOUCH);
    struct input_absinfo a{};
    if (ioctl(fd, EVIOCGABS(ABS_X), &a) >= 0) m.tx = a.value;
    if (ioctl(fd, EVIOCGABS(ABS_Y), &a) >= 0) m.ty = a.value;
  } else if (m.role == kLid) {
    if (ioctl(fd, EVIOCGSW(sizeof sw), sw) >= 0 && m.lid != nullptr) {
      struct input_event e{};
      e.type = EV_SW, e.code = SW_LID, e.value = bit(sw, SW_LID) ? 1 : 0;
      m.event(e);
    }
    return;
  } else if (m.role == kHome) {
    return;  // a press lost in the overrun is lost
  }
  if (!ok) {
    LOG("evdev: %s: its state cannot be read (%s): released", role_name(m.role), strerror(errno));
    m.gone();
    return;
  }
  struct input_event e{};
  e.type = EV_SYN, e.code = SYN_REPORT;
  m.event(e);
}
}  // namespace

int64_t Reader::monotonic_ns() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

bool Reader::add(int fd, const char* name, const Caps& caps, int role, int panel_w, int panel_h) {
  if (n_ >= kMaxDevices || running_) {
    close(fd);
    return false;
  }
  Device& d = dev_[n_++];
  d.fd = fd;
  snprintf(d.name, sizeof d.name, "%s", name);
  d.map = Mapper();
  d.map.role = role;
  d.map.configure(caps, panel_w, panel_h);
  d.map.lid = &lid_;
  d.map.home = &home_since_;
  d.have = 0;
  if (role == kLid) lid_.store(0);
  return true;
}

int Reader::open_all(const char* dir, const char* touch_path, int panel_w, int panel_h) {
  DIR* dp = opendir(dir);
  if (dp == nullptr) {
    LOG("evdev: %s cannot be listed (%s): no input", dir, strerror(errno));
    return 0;
  }
  int opened = 0;
  bool touch_found = false;
  // The names in order, so the log and the choice do not depend on the directory's order.
  char names[64][32];
  int nn = 0;
  while (struct dirent* de = readdir(dp)) {
    if (strncmp(de->d_name, "event", 5) != 0 || nn >= 64) continue;
    snprintf(names[nn++], sizeof names[0], "%.31s", de->d_name);
  }
  closedir(dp);
  qsort(names, size_t(nn), sizeof names[0], [](const void* a, const void* b) {
    return strcmp(static_cast<const char*>(a), static_cast<const char*>(b));
  });
  for (int k = 0; k < nn; ++k) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", dir, names[k]);
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      LOG("evdev: %s cannot be opened (%s): left out", path, strerror(errno));
      continue;
    }
    char name[80] = "?";
    if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) < 0) snprintf(name, sizeof name, "?");
    Caps caps;
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof caps.key), caps.key);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof caps.abs), caps.abs);
    ioctl(fd, EVIOCGBIT(EV_SW, sizeof caps.sw), caps.sw);
    ioctl(fd, EVIOCGPROP(sizeof caps.prop), caps.prop);
    for (int a = 0; a < ABS_CNT; ++a)
      if (caps.has_abs(a)) ioctl(fd, EVIOCGABS(a), &caps.absinfo[a]);
    char sys[PATH_MAX], real[PATH_MAX] = "";
    snprintf(sys, sizeof sys, "/sys/class/input/%s", names[k]);
    if (realpath(sys, real) == nullptr) real[0] = '\0';
    int role = classify(caps, name, real, touch_path);
    // One device per role: a second joypad or lid is left out.
    for (int i = 0; i < n_; ++i)
      if (dev_[i].map.role == role) role = kNone;
    if (role == kNone) {
      LOG("evdev: %s \"%s\": not used", names[k], name);
      close(fd);
      continue;
    }
    if (role == kTouch) touch_found = true;
    // Whether another process grabbed the device (EVIOCGRAB: its events then reach only that
    // process): our own grab is refused with EBUSY. Ours is let go at once; we never keep one.
    if (ioctl(fd, EVIOCGRAB, 1) == 0) ioctl(fd, EVIOCGRAB, 0);
    else if (errno == EBUSY)
      LOG("evdev: %s \"%s\": grabbed by another process (EVIOCGRAB): its events do not arrive",
          names[k], name);
    char label[80];
    snprintf(label, sizeof label, "%.12s \"%.60s\"", names[k], name);
    if (!add(fd, label, caps, role, panel_w, panel_h)) continue;
    if (role == kHome) {  // timestamps on the clock the main loop reads
      int clk = CLOCK_MONOTONIC;
      dev_[n_ - 1].map.mono_ts = ioctl(fd, EVIOCSCLOCKID, &clk) == 0;
    }
    if (role == kLid) {  // the lid's state now: a run started with the lid closed waits
      uint8_t sw[SW_CNT / 8 + 1] = {};
      if (ioctl(fd, EVIOCGSW(sizeof sw), sw) >= 0) lid_.store((sw[SW_LID / 8] >> (SW_LID % 8)) & 1);
    }
    if (role == kTouch)
      LOG("evdev: %s: %s, x %d..%d y %d..%d onto the bottom panel's %dx%d", label, role_name(role),
          caps.absinfo[ABS_X].minimum, caps.absinfo[ABS_X].maximum, caps.absinfo[ABS_Y].minimum,
          caps.absinfo[ABS_Y].maximum, panel_w, panel_h);
    else if (role == kJoypad)
      LOG("evdev: %s: %s, stick x %d..%d (flat %d) y %d..%d (flat %d)", label, role_name(role),
          caps.absinfo[ABS_X].minimum, caps.absinfo[ABS_X].maximum, caps.absinfo[ABS_X].flat,
          caps.absinfo[ABS_Y].minimum, caps.absinfo[ABS_Y].maximum, caps.absinfo[ABS_Y].flat);
    else
      LOG("evdev: %s: %s", label, role_name(role));
    ++opened;
  }
  if (!touch_found)
    LOG("evdev: no touchscreen at a path holding \"%s\": no touch", touch_path);
  return opened;
}

bool Reader::start() {
  if (running_) return true;
  if (pipe2(wake_, O_CLOEXEC | O_NONBLOCK) != 0) {
    LOG("FAIL evdev: no wake pipe (%s): no input", strerror(errno));
    return false;
  }
  running_ = true;
  thread_ = std::thread([this] { run(); });
  return true;
}

void Reader::stop() {
  if (running_) {
    (void)!write(wake_[1], "x", 1);
    thread_.join();
    running_ = false;
  }
  for (int i = 0; i < n_; ++i)
    if (dev_[i].fd >= 0) close(dev_[i].fd), dev_[i].fd = -1;
  n_ = 0;
  for (int& f : wake_)
    if (f >= 0) close(f), f = -1;
}

// The reader thread: msr-linux's input thread (input.h), the only caller of namespace
// input's functions. It waits in poll() on every device and the wake pipe, and reads each ready
// device until it would block.
void Reader::run() {
  struct pollfd p[kMaxDevices + 1];
  for (;;) {
    int np = 0;
    int idx[kMaxDevices];
    for (int i = 0; i < n_; ++i)
      if (dev_[i].fd >= 0) p[np] = {dev_[i].fd, POLLIN, 0}, idx[np++] = i;
    p[np] = {wake_[0], POLLIN, 0};
    if (poll(p, nfds_t(np + 1), -1) < 0) {
      if (errno == EINTR) continue;
      LOG("FAIL evdev: poll: %s: the input ends", strerror(errno));
      return;
    }
    if (p[np].revents != 0) return;
    for (int k = 0; k < np; ++k) {
      if (p[k].revents == 0) continue;
      Device& d = dev_[idx[k]];
      for (;;) {
        const ssize_t r = read(d.fd, d.buf + d.have, sizeof d.buf - d.have);
        if (r < 0 && (errno == EAGAIN || errno == EINTR)) break;
        if (r <= 0) {
          LOG("evdev: %s (%s) gone (%s): its input ends, what it held is released", d.name,
              role_name(d.map.role), r == 0 ? "end of file" : strerror(errno));
          d.map.gone();
          if (d.map.role == kLid) lid_.store(-1);
          close(d.fd);
          d.fd = -1;
          break;
        }
        d.have += size_t(r);
        const size_t whole = d.have / sizeof(struct input_event);
        for (size_t i = 0; i < whole; ++i) {
          struct input_event e;
          memcpy(&e, d.buf + i * sizeof e, sizeof e);
          d.map.event(e);
          if (d.map.resync) {
            d.map.resync = false;
            read_state(d.fd, d.map);
          }
        }
        d.have -= whole * sizeof(struct input_event);
        memmove(d.buf, d.buf + whole * sizeof(struct input_event), d.have);
      }
    }
  }
}

}  // namespace evdev
