// msr-linux --message on the device (message.h show()): the panels by dumb buffers
// (drm_ops.h), the answer by evdev.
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
#include "drm_ops.h"
#include "evdev.h"
#include "message.h"
#include "text.h"

namespace message {

namespace {

// Light text on a dark ground; the top's at 4x, the bottom's keys at 6x, with a 48-pixel margin.
constexpr uint32_t kFg = 0x00F0F0E8, kBg = 0x00182030, kKeysFg = 0x00F8D050;
constexpr int kTopScale = 4, kBottomScale = 6, kMargin = 48;

int64_t now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

struct Input {
  int fd[evdev::Reader::kMaxDevices];
  int role[evdev::Reader::kMaxDevices];
  int n = 0;
};

// The joypad and the home key's device under `dir`, by evdev::classify (the touchscreen and the
// lid answer nothing here).
void open_input(const char* dir, Input* in) {
  DIR* dp = opendir(dir);
  if (dp == nullptr) {
    LOG("message: %s cannot be listed (%s): no key can answer", dir, strerror(errno));
    return;
  }
  while (struct dirent* de = readdir(dp)) {
    if (strncmp(de->d_name, "event", 5) != 0 || in->n >= evdev::Reader::kMaxDevices) continue;
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;
    char name[80] = "?";
    if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) < 0) snprintf(name, sizeof name, "?");
    evdev::Caps caps;
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof caps.key), caps.key);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof caps.abs), caps.abs);
    ioctl(fd, EVIOCGBIT(EV_SW, sizeof caps.sw), caps.sw);
    ioctl(fd, EVIOCGPROP(sizeof caps.prop), caps.prop);
    // No touch path: a touchscreen classifies as nothing (it answers nothing here).
    const int role = evdev::classify(caps, name, nullptr, nullptr);
    if (role != evdev::kJoypad && role != evdev::kHome) {
      close(fd);
      continue;
    }
    in->fd[in->n] = fd, in->role[in->n] = role, ++in->n;
  }
  closedir(dp);
}

}  // namespace

int show(kms::Device* device, const kms::Panel panels[2], const char* top, const char* bottom,
         uint32_t mask, int timeout_s, const char* input_dir, uint32_t* key, char* err,
         size_t err_size) {
  *key = 0;
  kms::Dumb b[2];
  for (int i = 0; i < 2; ++i) {
    if (!kms::dumb_create(device, panels[i].width, panels[i].height, &b[i], err, err_size)) {
      if (i == 1) kms::dumb_destroy(device, &b[0]);
      return -1;
    }
    const text::Canvas c{b[i].px, int(panels[i].width), int(panels[i].height),
                         int(b[i].pitch / 4)};
    if (i == 0) text::draw(c, top, kTopScale, kMargin, kFg, kBg);
    else text::draw(c, bottom, kBottomScale, kMargin, kKeysFg, kBg);
  }
  for (int i = 0; i < 2; ++i) {
    const int r = kms::dumb_show(device, panels[i], b[i]);
    if (r != 0) {
      snprintf(err, err_size, "kms: %s cannot be set (%s)", panels[i].name, strerror(-r));
      kms::dumb_destroy(device, &b[0]);
      kms::dumb_destroy(device, &b[1]);
      return -1;
    }
  }
  Input in;
  open_input(input_dir, &in);
  if (in.n == 0) LOG("message: no joypad or home key found under %s", input_dir);
  const int64_t end = timeout_s > 0 ? now_ms() + int64_t(timeout_s) * 1000 : 0;
  int result = 0;
  while (result == 0) {
    int wait = -1;
    if (end != 0) {
      const int64_t left = end - now_ms();
      if (left <= 0) break;
      wait = int(left);
    }
    pollfd p[evdev::Reader::kMaxDevices];
    for (int i = 0; i < in.n; ++i) p[i] = pollfd{in.fd[i], POLLIN, 0};
    const int r = poll(p, nfds_t(in.n), wait);
    if (r < 0 && errno != EINTR) break;
    for (int i = 0; i < in.n && result == 0; ++i) {
      if ((p[i].revents & POLLIN) == 0) continue;
      input_event e[16];
      const ssize_t got = read(in.fd[i], e, sizeof e);
      for (ssize_t k = 0; k < got / ssize_t(sizeof e[0]); ++k) {
        const uint32_t a = answer(in.role[i], e[k], evdev::pad_bit(e[k].code), mask);
        if (a != 0) {
          *key = a;
          result = 1;
          break;
        }
      }
    }
  }
  for (int i = 0; i < in.n; ++i) close(in.fd[i]);
  kms::dumb_destroy(device, &b[0]);
  kms::dumb_destroy(device, &b[1]);
  return result;
}

bool board_open(kms::Device* device, const kms::Panel panels[2], Board* board, char* err,
                size_t err_size) {
  *board = Board{};
  for (int i = 0; i < 2; ++i) {
    board->canvas[i] =
        static_cast<uint32_t*>(malloc(size_t(panels[i].width) * panels[i].height * 4));
    if (board->canvas[i] == nullptr ||
        !kms::dumb_create(device, panels[i].width, panels[i].height, &board->b[i], err,
                          err_size)) {
      if (board->canvas[i] == nullptr) snprintf(err, err_size, "message: no memory for a panel");
      if (i == 1) kms::dumb_destroy(device, &board->b[0]);
      free(board->canvas[0]), free(board->canvas[1]);
      *board = Board{};
      return false;
    }
  }
  board->open = true;
  board_draw(board, panels, "", "");
  for (int i = 0; i < 2; ++i) {
    const int r = kms::dumb_show(device, panels[i], board->b[i]);
    if (r != 0) {
      snprintf(err, err_size, "kms: %s cannot be set (%s)", panels[i].name, strerror(-r));
      board_close(device, board);
      return false;
    }
  }
  return true;
}

void board_draw(Board* board, const kms::Panel panels[2], const char* top, const char* bottom) {
  if (!board->open) return;
  for (int i = 0; i < 2; ++i) {
    const int w = int(panels[i].width), h = int(panels[i].height);
    const text::Canvas c{board->canvas[i], w, h, w};
    if (i == 0) text::draw(c, top, kTopScale, kMargin, kFg, kBg);
    else text::draw(c, bottom, kBottomScale, kMargin, kKeysFg, kBg);
    for (int y = 0; y < h; ++y)
      memcpy(board->b[i].px + size_t(y) * (board->b[i].pitch / 4), board->canvas[i] + size_t(y) * w,
             size_t(w) * 4);
  }
}

void board_close(kms::Device* device, Board* board) {
  if (!board->open) return;
  kms::dumb_destroy(device, &board->b[0]);
  kms::dumb_destroy(device, &board->b[1]);
  free(board->canvas[0]), free(board->canvas[1]);
  *board = Board{};
}

}  // namespace message
