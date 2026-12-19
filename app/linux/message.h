// msr-linux --message: a text on the panels and a key to answer it, for BananaOS, whose menu
// shows nothing of what a program it starts prints. MSR.sh and run.sh use it for a refused dump,
// the install's result and the uninstall question; it is also callable from msr-linux itself
// (show()) for a later text such as a first start's progress.
//
// The panels: each gets a dumb buffer (a linear XRGB8888 buffer the CPU draws into, made with
// DRM_IOCTL_MODE_CREATE_DUMB, added as a framebuffer and mapped with DRM_IOCTL_MODE_MAP_DUMB)
// shown by a mode set (drmModeSetCrtc), no EGL and no GPU. The text goes on the top panel, the
// keys that answer it on the bottom one. When the answer has come each framebuffer is removed,
// which disables its CRTC, and the device is closed: the panels are left off, as msr-linux leaves
// them after a game, for BananaOS's menu to set its own mode when it takes them back.
//
// The answer: a press (EV_KEY value 1; not a repeat, not a release) of one of the asked joypad
// keys, by the labels pad_bit (evdev.h) gives them, or of the home key, read from the evdev
// devices classify() names. Presses made before the text is shown are not read: the devices are
// opened after it. Nothing is grabbed.
#ifndef APP_LINUX_MESSAGE_H
#define APP_LINUX_MESSAGE_H

#include <linux/input.h>
#include <stddef.h>
#include <stdint.h>

#include "drm_ops.h"
#include "kms.h"

namespace kms {
struct Device;
}

namespace message {

// The home key's answer, beside the joypad's PAD bits (evdev.h pad_bit).
constexpr uint32_t kHome = 1u << 31;

// "a,y" or "any" into PAD bits: a b x y l r start select up down left right, comma-separated;
// "any" all of them. False on an unknown name or an empty list.
bool parse_keys(const char* list, uint32_t* mask);
// The name of one answer bit ("a", "home", ...); "none" for 0.
const char* key_name(uint32_t bit);
// The answer an event of a device with `role` (evdev.h Role) gives, `pad` being the PAD bit of its
// code (evdev::pad_bit): that bit for a joypad key pressed that is in `mask`, kHome for a press of
// the home device's key; 0 otherwise.
uint32_t answer(int role, const struct input_event& e, uint32_t pad, uint32_t mask);
// The bottom panel's default text for `mask`: "Press A" or "Press A or Y" and so on.
void keys_text(uint32_t mask, char* out, size_t out_size);

// Shows `top` and `bottom` on the two panels (already chosen, kms::choose) and waits up to
// timeout_s seconds (0: no limit) for an answer from `mask` or the home key, read from the evdev
// devices under `input_dir`. 1 with *key the answer, 0 when the time ran out (*key 0), -1 with
// `err` when the panels cannot be shown.
int show(kms::Device* device, const kms::Panel panels[2], const char* top, const char* bottom,
         uint32_t mask, int timeout_s, const char* input_dir, uint32_t* key, char* err,
         size_t err_size);

// Text on the panels that the program changes while it works (prelink.h: the first start's
// progress), without waiting for a key: open() makes and shows a dumb buffer on each panel,
// draw() redraws them, close() removes them (the panels go off, as after show()). Each text is
// drawn whole into memory first and then copied into the scanned-out buffer, so a panel shows the
// old text or the new one, never a cleared one between them.
struct Board {
  kms::Dumb b[2];
  uint32_t* canvas[2] = {nullptr, nullptr};
  bool open = false;
};
// False with `err` when the panels cannot be shown (nothing is left made).
bool board_open(kms::Device* device, const kms::Panel panels[2], Board* board, char* err,
                size_t err_size);
void board_draw(Board* board, const kms::Panel panels[2], const char* top, const char* bottom);
void board_close(kms::Device* device, Board* board);

}  // namespace message

#endif  // APP_LINUX_MESSAGE_H
