// The app's input half, without the platform: the platform's input events (Android: Input.java
// through the JNI entry points of input.cpp; Linux: the evdev reader, app/linux/evdev.cpp) become
// one sample in the boundary's input block
// (runtime/shared/boundary.h, "Input"), written by the platform's input thread and (its angles)
// the sensor thread, one at a time under g_mu (below). The guest copies the latest sample into
// HID's shared memory once per frame (runtime/hle/ipc_hid.cpp).
//
// A touch is mapped to the 3DS bottom screen as the app draws it (app.cpp, present(): the image
// at the largest size its surface holds, centred, blit.h; on the RG DS 2.0x, the whole lower
// panel): input.h, touch_pixel. A finger off the image, or before the first
// frame placed it, is no touch: the 3DS has no touch outside its screen, and nothing is clamped
// onto the edge.
//
// The left stick is the circle pad (input.h, stick_cpad), and every sample goes through
// boundary::write_sample, whose latch keeps a press shorter than one guest frame for the next
// frame the guest reads.
//
// The control page is used only under g_mu: input_attach (the render thread) swaps it under the
// lock, so once input_attach(nullptr) has returned no input-thread write into the old page is in
// flight, and the render thread may unmap it - as it does between the runs of a savestate's load
// (app.cpp, run()) while the input thread goes on taking events.
//
// The sensor thread (motion.cpp) writes the sample's angles (input_gyro). The sample's two
// writers take turns under g_mu: each changes its own fields of g_sample and writes
// the whole sample (boundary::write_sample) inside the lock, so the boundary's input block still
// has one writer at a time (its sequence lock needs no more), every sample holds the newest
// buttons, stick, touch and angles together, and the latch sees every sample in order. A field is
// read outside the lock only by the thread that writes it: the functions of namespace input are
// called by one thread, the platform's input thread (input.h).
#include <math.h>

#include <atomic>
#include <mutex>

#include "app_core.h"
#include "app_log.h"
#include "chord.h"
#include "input.h"
#include "menu.h"

namespace {

std::mutex g_mu;                         // g_control, and every write through it
boundary::Control* g_control = nullptr;  // under g_mu: set by the render thread, used by the input thread
int g_place[5];                          // x, y, w, h, width; valid once g_placed is 1
uint32_t g_placed = 0;
boundary::Input g_sample;                // the input thread's latest sample
boundary::Latch g_latch;                 // the buttons latched for the guest (input thread only)
Chord g_chord;                           // the stick clicks (input thread only, chord.h)
uint32_t g_pad_held = 0;                 // the pad as the platform gave it last, SELECT included
// The in-game menu (menu.h; input thread only). While it is open the game gets nothing: at its
// opening the buttons, the stick and the touch are released for the game, and the pad's presses
// become the menu's keys. g_menu_mask holds the buttons that were down when it closed: they stay
// up for the game until released, so the A that chose "Resume" is not the game's A.
bool g_menu_was = false;
uint32_t g_menu_mask = 0;
float g_stick[2] = {0, 0};               // the stick as the platform gave it last
std::atomic<int> g_dead_zone{10};        // percent (input_dead_zone)

// Changes the sample by `set` and writes it, under g_mu.
template <class F>
void publish(F set) {
  std::lock_guard<std::mutex> l(g_mu);
  set(g_sample);
  if (g_control != nullptr) boundary::write_sample(*g_control, g_latch, g_sample);
  // Before the boundary exists the sample is only kept: it is written with the next event.
}

// The game's pad from the held one: SELECT left out while a load's chord holds it (chord.h).
void set_pad(uint32_t held) {
  const uint32_t pad = g_chord.pad(held & ~g_menu_mask, kPadSelect);
  if (pad == g_sample.pad) return;
  publish([pad](boundary::Input& in) { in.pad = pad; });
  LOG("input: pad 0x%03x", unsigned(pad));
}

uint32_t cpad_now() {
  return stick_cpad(g_stick[0], g_stick[1], float(g_dead_zone.load(std::memory_order_relaxed)) / 100.0f);
}

// Whether the menu has the input, with what its opening and closing do to the game's sample.
// Called at each event: the render thread closes the menu by itself ("Resume"), so its closing
// is seen at the first event after it.
bool menu_has_input() {
  const bool open = core::menu_showing();
  if (open && !g_menu_was) {
    g_menu_was = true;
    g_chord.release();
    g_chord.pad(0, kPadSelect);
    publish([](boundary::Input& in) {
      in.pad = 0;
      in.cpad = 0;
      in.touch_xy = 0;
      in.touch_down = 0;
    });
    LOG("input: the menu is open: the buttons, the stick and the touch released for the game");
  } else if (!open && g_menu_was) {
    g_menu_was = false;
    g_menu_mask = g_pad_held;
    const uint32_t cpad = cpad_now();
    if (cpad != g_sample.cpad) publish([cpad](boundary::Input& in) { in.cpad = cpad; });
    LOG("input: the menu is closed: the game has the input again (held 0x%03x kept up until released)",
        unsigned(g_menu_mask));
  }
  return open;
}

}  // namespace

void input_attach(boundary::Control* control) {
  std::lock_guard<std::mutex> l(g_mu);
  g_control = control;
}

void input_gyro(uint32_t yaw, uint32_t pitch, uint32_t roll, const int32_t grav[3]) {
  const int32_t gx = grav[0], gy = grav[1], gz = grav[2];
  publish([yaw, pitch, roll, gx, gy, gz](boundary::Input& in) {
    in.gyro_yaw = yaw;
    in.gyro_pitch = pitch;
    in.gyro_roll = roll;
    in.grav_x = gx;
    in.grav_y = gy;
    in.grav_z = gz;
  });
}

void input_place(int x, int y, int w, int h, int width) {
  const int v[5] = {x, y, w, h, width};
  for (int i = 0; i < 5; ++i) __atomic_store_n(&g_place[i], v[i], __ATOMIC_RELAXED);
  __atomic_store_n(&g_placed, 1u, __ATOMIC_RELEASE);
  LOG("input: bottom screen %dx240 drawn at x=%d y=%d size %dx%d takes the touches", width, x, y,
      w, h);
}

void input_dead_zone(int percent) {
  g_dead_zone.store(percent < 0 ? 0 : percent > 100 ? 100 : percent, std::memory_order_relaxed);
}

namespace input {

void pad(uint32_t bits) {
  bits &= boundary::kPadMask;
  if (menu_has_input()) {
    // PAD bits ("PAD State"): A 0, B 1, right 4, left 5, up 6, down 7.
    static const struct { uint32_t bit; int key; } keys[] = {
        {1u << 6, menu::kKeyUp},   {1u << 7, menu::kKeyDown},  {1u << 5, menu::kKeyLeft},
        {1u << 4, menu::kKeyRight}, {1u << 0, menu::kKeyAccept}, {1u << 1, menu::kKeyBack}};
    const uint32_t pressed = bits & ~g_pad_held;
    g_pad_held = bits;
    for (const auto& k : keys)
      if ((pressed & k.bit) != 0) core::menu_key(k.key);
    return;
  }
  g_menu_mask &= bits;  // a button released is the game's again
  g_pad_held = bits;
  set_pad(g_pad_held);
}

void menu_button(bool down) {
  if (!down) return;
  const bool open = core::menu_toggle();
  LOG("input: the menu key: the menu %s", open ? "opens" : "closes, or cannot open yet");
  menu_has_input();
}

// chord.h: L3 (0) and R3 (1), pressed or released: a mark, R3's counter, or a savestate's save
// or load for the render thread (app.cpp, state_want), which asks the guest at its next frame.
void thumb(int which, bool down) {
  if (menu_has_input()) return;  // no mark, counter or savestate chord under the menu
  const bool select = (g_pad_held & kPadSelect) != 0;
  switch (g_chord.click(which, down, select)) {
    case ChordAction::kNone:
      break;
    case ChordAction::kMark:
      mark();
      break;
    case ChordAction::kCounter:
      core::counter();
      break;
    case ChordAction::kSave:
      LOG("input: L3+R3: save the state");
      state_want(boundary::kStateSave);
      break;
    case ChordAction::kLoad:
      LOG("input: SELECT+L3+R3: load the state; SELECT is kept from the game until it is released");
      set_pad(g_pad_held);  // SELECT taken back from the game
      state_want(boundary::kStateLoad);
      break;
  }
}

void touch(bool down, float x, float y) {
  if (menu_has_input()) return;
  uint32_t xy = 0, touched = 0;
  if (down && __atomic_load_n(&g_placed, __ATOMIC_ACQUIRE) != 0) {
    int p[5];
    for (int i = 0; i < 5; ++i) p[i] = __atomic_load_n(&g_place[i], __ATOMIC_RELAXED);
    touched = touch_pixel(p, x, y, &xy) ? 1 : 0;
  }
  if (xy == g_sample.touch_xy && touched == g_sample.touch_down) return;
  if (touched != g_sample.touch_down)
    LOG("input: touch %s at %.1f %.1f -> %u %u", touched ? "down" : "up", double(x), double(y),
        unsigned(xy & 0xFFFF), unsigned(xy >> 16));
  publish([xy, touched](boundary::Input& in) {
    in.touch_xy = xy;
    in.touch_down = touched;
  });
}

void stick(float x, float y) {
  g_stick[0] = x, g_stick[1] = y;
  if (menu_has_input()) return;
  const uint32_t cpad = cpad_now();
  if (cpad == g_sample.cpad) return;
  if (cpad == 0 || g_sample.cpad == 0)  // a line when the stick leaves or reaches the centre
    LOG("input: stick %.2f %.2f -> cpad %d %d", double(x), double(y), int(int16_t(cpad & 0xFFFF)),
        int(int16_t(cpad >> 16)));
  publish([cpad](boundary::Input& in) { in.cpad = cpad; });
}

// The platform's buttons stopped reaching the app (Android: the window lost the focus). What is
// held now would stay held for the game until the same control moves again:
// every button (SELECT included) is released, the stick centred and both clicks counted as up
// with no action (chord.h, release). The touch is left alone: its own end (Android's
// ACTION_UP/CANCEL) ends it, as before.
void lost(const char* why) {
  g_chord.release();
  g_pad_held = 0;
  const bool held = g_sample.pad != 0 || g_sample.cpad != 0;
  if (held) {
    publish([](boundary::Input& in) {
      in.pad = 0;
      in.cpad = 0;
    });
  }
  g_chord.pad(0, kPadSelect);  // ends a load's hold on SELECT
  LOG("input: %s: %s", why, held ? "the buttons and the stick released" : "nothing held");
}

// L3 - the app_mark word's one writer: one mark more for the guest, which logs it and writes it
// into the run's recording at the frame it reads it (runtime/shared/boundary.h, "Marks"). Before
// the boundary exists there is no run to mark.
void mark() {
  std::lock_guard<std::mutex> l(g_mu);
  boundary::Control* c = g_control;
  if (c == nullptr) {
    LOG("input: mark: no run to mark");
    return;
  }
  boundary::send_mark(*c);
  LOG("input: mark %u written for the guest", unsigned(boundary::load(c->app_mark)));
}

// The app_event word's one writer, as for the input block: HOME (boundary::kEventHome) or SLEEP
// (kEventSleep) for the game, taken by the guest at a later frame once APT can take a
// notification (runtime/shared/boundary.h, "System events"). Before the boundary exists there is
// no game to tell; after the run's end the word is written and nobody reads it.
void system_event(uint32_t event) {
  const char* name = event == boundary::kEventHome    ? "HOME"
                     : event == boundary::kEventSleep ? "SLEEP"
                                                      : nullptr;
  if (name == nullptr) {
    LOG("FAIL system event %d: not HOME or SLEEP, not sent", int(event));
    return;
  }
  std::lock_guard<std::mutex> l(g_mu);
  boundary::Control* c = g_control;
  if (c == nullptr) {
    LOG("system event %s: no run to tell", name);
    return;
  }
  boundary::send_event(*c, event);
  LOG("system event %s written for the guest (app_event 0x%08x)", name,
      unsigned(boundary::load(c->app_event)));
}

}  // namespace input
