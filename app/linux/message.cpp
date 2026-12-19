// msr-linux --message (message.h): the keys asked for and the answer an event gives.
#include "message.h"

#include <stdio.h>
#include <string.h>

#include "evdev.h"

namespace message {

namespace {
// The names, in the order the bottom panel lists them, with their PAD bits (evdev.h pad_bit).
struct Name {
  const char* name;
  const char* label;
  uint32_t bit;
};
constexpr Name kNames[] = {
    {"a", "A", 1u << 0},          {"b", "B", 1u << 1},         {"x", "X", 1u << 10},
    {"y", "Y", 1u << 11},         {"l", "L", 1u << 9},         {"r", "R", 1u << 8},
    {"start", "START", 1u << 3},  {"select", "SELECT", 1u << 2}, {"up", "Up", 1u << 6},
    {"down", "Down", 1u << 7},    {"left", "Left", 1u << 5},   {"right", "Right", 1u << 4},
};
constexpr uint32_t kAll = 0xFFFu;
}  // namespace

bool parse_keys(const char* list, uint32_t* mask) {
  *mask = 0;
  if (list == nullptr || *list == '\0') return false;
  if (strcmp(list, "any") == 0) {
    *mask = kAll;
    return true;
  }
  const char* p = list;
  while (true) {
    const char* e = strchr(p, ',');
    const size_t n = e != nullptr ? size_t(e - p) : strlen(p);
    bool found = false;
    for (const Name& k : kNames)
      if (strlen(k.name) == n && strncmp(k.name, p, n) == 0) {
        *mask |= k.bit;
        found = true;
      }
    if (!found) {
      *mask = 0;
      return false;
    }
    if (e == nullptr) return true;
    p = e + 1;
  }
}

const char* key_name(uint32_t bit) {
  if (bit == kHome) return "home";
  for (const Name& k : kNames)
    if (k.bit == bit) return k.name;
  return "none";
}

uint32_t answer(int role, const struct input_event& e, uint32_t pad, uint32_t mask) {
  if (e.type != EV_KEY || e.value != 1) return 0;  // a press: not a release (0), not a repeat (2)
  if (role == evdev::kHome) return kHome;
  if (role != evdev::kJoypad) return 0;
  return (pad & mask) != 0 ? pad : 0;
}

void keys_text(uint32_t mask, char* out, size_t out_size) {
  if (out_size == 0) return;
  if ((mask & kAll) == kAll) {
    snprintf(out, out_size, "Press any key");
    return;
  }
  const char* names[16];
  int n = 0;
  for (const Name& k : kNames)
    if ((mask & k.bit) != 0) names[n++] = k.label;
  size_t at = size_t(snprintf(out, out_size, "Press"));
  for (int i = 0; i < n && at < out_size; ++i)
    at += size_t(snprintf(out + at, out_size - at, "%s%s", i == 0 ? " " : i == n - 1 ? " or " : ", ",
                          names[i]));
}

}  // namespace message
