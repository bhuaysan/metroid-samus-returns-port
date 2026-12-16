// The app's input half (app/jni/input_core.cpp): the render thread tells it where the boundary's
// control page is and where the bottom screen is drawn; the platform's input events (Android:
// Input.java on the UI thread, input.cpp; Linux: the evdev reader thread, app/linux/evdev.cpp)
// arrive through namespace input below and are written into the boundary's input block from
// there.
#ifndef APP_JNI_INPUT_H
#define APP_JNI_INPUT_H

#include <math.h>

#include "../../runtime/shared/boundary.h"

// The RG DS's left stick as the 3DS circle pad: Android's AXIS_X and AXIS_Y, each -1..1 with +1
// right and +1 down (MotionEvent's joystick axes), become X and Y of boundary::Input::cpad, each
// -kCpadMax..kCpadMax with Y positive up (docs/reference/HID Shared Memory - 3dbrew.html, PAD
// entry +0xC). Within a radius of kStickDeadZone of the centre the pad is centred (0, 0) - a
// choice to keep a resting stick's noise out of the guest; outside it each axis is scaled by
// kCpadMax and rounded to the nearest integer. The game has its own dead zone, far larger. A
// value that is not a number is centred.
//
// The result never lies further than kCpadMax from the centre: the 3DS's pad is circular (the
// page's range is per axis, "approximately -0x9C - 0x9C", and its stick is a circle pad), so a
// stick vector longer than 1 - a square-gated stick's diagonal reaches (1, 1), length 1.41 - is
// shortened to length 1 in its own direction before the scaling, and a rounded vector that ends
// beyond kCpadMax steps its larger axis one unit toward 0 until it is inside. Clamping each axis
// instead would put a full diagonal at (156, 156), radius 220, which no 3DS reports. An
// infinite axis is taken as 2 of its sign first, so its direction survives the shortening.
// `dead` is that radius: the menu's "Stick dead zone" sets it for the run (input_dead_zone).
constexpr float kStickDeadZone = 0.10f;
inline uint32_t stick_cpad(float x, float y, float dead = kStickDeadZone) {
  if (!(x == x) || !(y == y)) return 0;
  x = x < -2.0f ? -2.0f : x > 2.0f ? 2.0f : x;
  y = y < -2.0f ? -2.0f : y > 2.0f ? 2.0f : y;
  if (x * x + y * y < dead * dead) return 0;
  const int32_t m = boundary::kCpadMax;
  float fx = x, fy = -y;
  const double len2 = double(x) * x + double(y) * y;
  if (len2 > 1.0) {
    const double s = 1.0 / sqrt(len2);
    fx = float(double(fx) * s);
    fy = float(double(fy) * s);
  }
  int32_t cx = int32_t(roundf(fx * float(m))), cy = int32_t(roundf(fy * float(m)));
  while (cx * cx + cy * cy > m * m) {
    int32_t& big = (cx < 0 ? -cx : cx) >= (cy < 0 ? -cy : cy) ? cx : cy;
    big += big < 0 ? 1 : -1;
  }
  return boundary::cpad_word(cx, cy);
}

// A touch at surface point (x, y) (MotionEvent's coordinates, from the surface's top
// left) on the bottom screen drawn at `place` = {left, top, w, h, width} (input_place: an image
// of width x 240 pixels at its top-left corner (left, top), w x h on the surface): bottom-screen
// pixel (floor((x - left) * width / w), floor((y - top) * 240 / h)), (0, 0) the image's top left
// packed as boundary::Input::touch_xy (x | y << 16); true when that pixel is on
// the screen. Computed in double, where (x - left) * width is exact for every float x, so the
// floor is exact: a point on the line between two surface pixels that show image pixels n - 1
// and n gives n, at 2.0x on the RG DS surface pixel 2n and 2n + 1 both give n. A point off the
// image (left of it, above it, at or beyond its right or bottom edge), or not a number, is no
// touch: the 3DS has no touch outside its screen, and nothing is clamped onto the edge. The
// size is the one present() draws (blit.h, place), so the mapping follows its scale.
inline bool touch_pixel(const int place[5], float x, float y, uint32_t* xy) {
  const int left = place[0], top = place[1], w = place[2], h = place[3], width = place[4];
  if (w <= 0 || h <= 0 || width <= 0) return false;
  const double tx = floor((double(x) - left) * width / w);
  const double ty = floor((double(y) - top) * double(boundary::kTouchHeight) / h);
  if (!(tx >= 0 && ty >= 0 && tx < double(boundary::kTouchWidth) && tx < double(width) &&
        ty < double(boundary::kTouchHeight)))
    return false;  // also NaN
  *xy = uint32_t(tx) | uint32_t(ty) << 16;
  return true;
}

// SELECT's bit of "PAD State" (docs/reference/HID Shared Memory - 3dbrew.html, bit 2; Input.java).
constexpr uint32_t kPadSelect = 1u << 2;

// The boundary's control page, once created and before the guest starts, or nullptr (the render
// thread). Once it has returned, no write of the UI thread into the page it replaced is in flight.
void input_attach(boundary::Control* control);
// app.cpp: a savestate's save (boundary::kStateSave) or load (kStateLoad) the player asked for
// (the UI thread, chord.h); the render thread asks the guest for it at its next frame.
void state_want(uint32_t kind);
// The sensor thread's (motion.cpp) new accumulated angles (boundary.h, "Motion"), written into
// the sample with its other words, together with the gravity (x, y, z,
// boundary::kGravityUnitsPerG units; all 0: none).
void input_gyro(uint32_t yaw, uint32_t pitch, uint32_t roll, const int32_t grav[3]);
// Where the bottom screen's image of `width` x 240 pixels is drawn on its surface: top-left
// corner (x, y), counted from the surface's top left as touches are, and size w x h (the render
// thread, at the first frame).
void input_place(int x, int y, int w, int h, int width);
// The stick's dead zone in percent of its range (0..100; kStickDeadZone is 10), from the menu's
// settings (app.cpp: at the run's start and when the player changes it). The stick's next event
// is mapped with it.
void input_dead_zone(int percent);

// The platform's input events, each mapped and written into the boundary's input block
// (input_core.cpp). All are called by one thread, the platform's input thread (Android's UI
// thread, the Linux app's evdev reader), which also owns the state they keep between calls.
namespace input {
// The 3DS buttons held: PAD bits 0-11 ("PAD State"); bits above are dropped.
void pad(uint32_t bits);
// L3 (which 0) or R3 (1) pressed or released (chord.h: the mark, the counter, the savestates).
void thumb(int which, bool down);
// The first finger on the bottom screen's surface at (x, y) (from its top left, in surface
// pixels), or lifted (down false); mapped by touch_pixel onto where input_place said the image is.
void touch(bool down, float x, float y);
// The left stick, each axis -1..1, +1 right and down (stick_cpad).
void stick(float x, float y);
// The buttons stopped reaching the app (`why` names it in the log): all released, the stick
// centred, the clicks up with no action; the touch is left alone.
void lost(const char* why);
// The menu key pressed or released (Linux: the joypad's BTN_MODE). A press opens the
// in-game menu or closes it (core::menu_toggle). While the menu is open the game gets no button,
// stick or touch: the d-pad, A and B go to the menu as keys (menu.h), and a button still held
// when the menu closes stays up for the game until it is released.
void menu_button(bool down);
// One mark more for the guest (L3; boundary.h "Marks").
void mark();
// HOME (boundary::kEventHome) or SLEEP (kEventSleep) for the game (boundary.h "System events");
// any other value is refused by name.
void system_event(uint32_t event);
}  // namespace input

#endif  // APP_JNI_INPUT_H
