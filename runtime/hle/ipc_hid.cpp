// The input service "hid:USER": its shared memory block, five events, the sensor commands and
// the --input-script input source.
// Command headers: 3dbrew "HID Services" (https://www.3dbrew.org/wiki/HID_Services). Each
// command's reply: its own saved page. The shared memory layout: 3dbrew "HID Shared Memory"
// (https://www.3dbrew.org/wiki/HID_Shared_Memory); this title's image uses its size and section
// offsets (docs/titles/msr.md, section 12). All are listed in docs/reference/SOURCES.md. Only
// what this title asks for is answered.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {

// GetIPCHandles' shared memory block and the five events, made by the first request. HID keeps
// one reference to each, so they live while HID does.
KObject* g_shared = nullptr;
KObject* g_events[5] = {};

// HID Shared Memory's saved page gives the size 0x2B0 and sections at 0xA8, 0x108, 0x158 and
// 0x238 for System-version v4.4 - 9.0.0-20 (3dbrew "HID Shared Memory",
// https://www.3dbrew.org/wiki/HID_Shared_Memory). This title's image confirms the same layout:
// its GetIPCHandles caller maps the returned 0x2B0 block as one 0x1000 page with permission 1
// and stores pointers at block +0xA8, +0x108, +0x158 and +0x238; the wrapper sends command
// 0x000A0000 (docs/titles/msr.md, section 12).
constexpr uint32_t kSharedSize = 0x1000;

// GyroscopeLowCalibrateParam: nine s16 at offsets 0x0-0x10 in the page's order x, z, y, each a
// zero point, positive unit point and negative unit point (3dbrew "HID:GetGyroscopeLowCalibrateParam",
// https://www.3dbrew.org/wiki/HID:GetGyroscopeLowCalibrateParam). Reply words 2-6 (20 bytes)
// hold them and a zero padding halfword.
// ASSUMPTION: the values are zero point 0 and unit points +468/-468 on each axis, with the last
// halfword zero; the saved page gives the layout only, and no site in this title's image has
// been checked; flips if this title's image or the device gives other values.
constexpr int16_t kUnitPoint = 468;
constexpr int16_t kCalibrate[10] = {0, kUnitPoint, -kUnitPoint, 0, kUnitPoint, -kUnitPoint,
                                    0, kUnitPoint, -kUnitPoint, 0};

// GetGyroscopeLowRawToDpsCoefficient's word 2 is a 32-bit float (3dbrew
// "HID:GetGyroscopeLowRawToDpsCoefficient",
// https://www.3dbrew.org/wiki/HID:GetGyroscopeLowRawToDpsCoefficient); 0x3F800000 is 1.0f.
// ASSUMPTION: its value is 1.0f; the saved page gives no value and no site in this title's
// image has been checked; flips if this title's image or the device gives another coefficient.
constexpr uint32_t kRawToDpsBits = 0x3F800000u;

// --input-script: from frame g_script[i].frame on, the buttons g_script[i].pad are held and the
// circle pad stands at g_script[i].cpad, until the next line's frame. g_script_count 0: no
// script, nothing is written. A line of anchor k (from 1) counts its frame from the frame at
// which anchor k was seen; a line of anchor 0 counts from frame 0. touch_xy and touch_down are
// the touch screen's (" TOUCH <x> <y>"), 0 when the line has none.
struct ScriptLine {
  uint32_t frame, pad, cpad, anchor, touch_xy, touch_down;
};
// An anchor: "@ open /<name>", the next OpenFile of that name in the save archive, or
// "@ romfs /<path>", the next RomFS read that touches that file's data. It is watched once every
// line before it is held and the anchor before it was seen ("the next": an event before that does
// not count); the frame it is seen at is the VBlank pairs raised by then, the clock of every
// other line.
enum class AnchorKind : uint8_t { open, romfs };
struct Anchor {
  AnchorKind kind;
  char name[256];         // as the script writes it, with its leading '/'
  uint32_t first_line;    // the index of its first line: the lines before are held when it is watched
  uint32_t frame;         // the frame it was seen at, once seen
  uint64_t begin, end;    // romfs: the file's data in the level-3 image, [begin, end)
};
Anchor* g_anchors = nullptr;
uint32_t g_anchor_count = 0, g_anchor_next = 0;   // g_anchor_next: the one watched, or count
uint32_t g_frame_now = 0;   // the VBlank pairs raised so far, as hid_input_frame was last told
// The lines are as many as the file holds; the file itself is refused from kScriptMax bytes on.
constexpr size_t kScriptMax = 16u << 20;
ScriptLine* g_script = nullptr;
uint32_t g_script_count = 0, g_script_next = 0;
// A line of the script has " TOUCH" or " TOUCH up": then the touch section is written every
// frame; a script without either writes none.
bool g_script_touch = false;
uint32_t g_script_touch_xy = 0, g_script_touch_down = 0;   // the touch of the line held now
uint32_t g_pad = 0;           // the buttons held now
uint32_t g_cpad = 0;          // the circle pad now: X in bits 0-15, Y in 16-31 (s16 each)
uint32_t g_entry_pad = 0;     // the PAD state of the entry written last, bits 28-31 included
uint32_t g_pad_updates = 0;   // PAD entries written so far

// Sensor flags from Enable/DisableAccelerometer and Enable/DisableGyroscopeLow, and how many
// sensor entries were written so far (the index into each ring).
bool g_accel_on = false;
uint32_t g_accel_updates = 0;
bool g_gyro_on = false;
uint32_t g_gyro_entries = 0;
// The turn carried between gyroscope updates. EnableGyroscopeLow drops it; with no input source
// no turn is taken, so it stays zero here.
double g_gyro_carry[3] = {};

// HID Shared Memory, "PAD State": bits 0-11 are these buttons, in this order.
constexpr const char* kButtons[12] = {"A",  "B",    "SELECT", "START", "RIGHT", "LEFT",
                                      "UP", "DOWN", "R",      "L",     "X",     "Y"};

// HID Shared Memory, entry +0xC: "The range for these fields is approximately: -0x9C
// (bottom/left) - 0x9C(top/right)"; a script value outside it is refused.
constexpr int32_t kCpadMax = 0x9C;

// One coordinate of " CPAD <x> <y>": an optional '-' and 1 to 3 decimal digits, at most kCpadMax
// in size. On success *p is past it.
bool script_coordinate(const char** p, const char* end, int32_t* v) {
  const char* q = *p;
  const bool negative = q < end && *q == '-';
  if (negative) ++q;
  int32_t n = 0, digits = 0;
  for (; q < end && *q >= '0' && *q <= '9' && digits < 4; ++q, ++digits) n = n * 10 + (*q - '0');
  if (digits == 0 || digits > 3 || n > kCpadMax) return false;
  *v = negative ? -n : n;
  *p = q;
  return true;
}

// One coordinate of " TOUCH <x> <y>": 1 to 3 decimal digits, below `limit`. On success *p is
// past it.
bool script_pixel(const char** p, const char* end, uint32_t limit, uint32_t* v) {
  const char* q = *p;
  uint32_t n = 0, digits = 0;
  for (; q < end && *q >= '0' && *q <= '9' && digits < 4; ++q, ++digits) n = n * 10 + uint32_t(*q - '0');
  if (digits == 0 || digits > 3 || n >= limit) return false;
  *v = n;
  *p = q;
  return true;
}

// One line of the script, [p, end): "<frame> <buttons>", the frame a decimal from 1 to
// 999999999, the buttons "none" or names of kButtons joined by '+', each at most once; then,
// optionally, " CPAD <x> <y>": the circle pad's X and Y in the units of the PAD entry's +0xC
// field, each from -kCpadMax to kCpadMax. A line without it centres the pad (0, 0). Then,
// optionally, " TOUCH <x> <y>": the bottom screen touched at pixel (x, y), x 0-319 and y 0-239
// with (0, 0) at its top left; a line without it leaves the screen untouched. Or " TOUCH up":
// untouched, as a line without it, but the script then writes the touch section (*touch_part).
bool script_line(const char* p, const char* end, uint32_t* frame, uint32_t* pad, uint32_t* cpad,
                 uint32_t* touch_xy, uint32_t* touch_down, bool* touch_part) {
  uint32_t n = 0, digits = 0;
  for (; p < end && *p >= '0' && *p <= '9' && digits < 10; ++p, ++digits)
    n = n * 10 + uint32_t(*p - '0');
  if (digits == 0 || digits > 9 || n == 0 || p == end || *p != ' ') return false;
  *frame = n;
  *pad = 0;
  *cpad = 0;
  *touch_xy = *touch_down = 0;
  *touch_part = false;
  ++p;
  // The buttons end at the line's end or at the space before "CPAD" or "TOUCH".
  const char* buttons_end = static_cast<const char*>(memchr(p, ' ', size_t(end - p)));
  if (buttons_end == nullptr) buttons_end = end;
  const char* c = buttons_end;
  if (end - c >= 6 && memcmp(c, " CPAD ", 6) == 0) {
    int32_t x = 0, y = 0;
    c += 6;
    if (!script_coordinate(&c, end, &x) || c == end || *c++ != ' ' ||
        !script_coordinate(&c, end, &y))
      return false;
    *cpad = (uint32_t(x) & 0xFFFF) | uint32_t(y) << 16;
  }
  if (end - c == 9 && memcmp(c, " TOUCH up", 9) == 0) {
    c = end;
    *touch_part = true;
  } else if (end - c >= 7 && memcmp(c, " TOUCH ", 7) == 0) {
    uint32_t x = 0, y = 0;
    c += 7;
    *touch_part = true;
    if (!script_pixel(&c, end, 320, &x) || c == end || *c++ != ' ' || !script_pixel(&c, end, 240, &y))
      return false;
    *touch_xy = x | y << 16;
    *touch_down = 1;
  }
  if (c != end) return false;
  end = buttons_end;
  if (end - p == 4 && memcmp(p, "none", 4) == 0) return true;
  for (;;) {
    const char* q = p;
    while (q < end && *q != '+') ++q;
    const size_t length = size_t(q - p);
    uint32_t bit = 0;
    while (bit < 12 && (strlen(kButtons[bit]) != length || memcmp(p, kButtons[bit], length) != 0))
      ++bit;
    if (bit == 12 || (*pad >> bit & 1) != 0) return false;
    *pad |= 1u << bit;
    if (q == end) return true;
    p = q + 1;
  }
}

// HID Shared Memory, "PAD State": bit 28 "Circle pad right (X >= 41)", 29 "left (X <= -41)", 30
// "up (Y >= 41)", 31 "down (Y <= -41)"; "Bit28-31 only apply to the PAD fields in the array
// entries".
uint32_t cpad_bits(uint32_t cpad) {
  const int32_t x = int16_t(cpad & 0xFFFF), y = int16_t(cpad >> 16);
  return (x >= 41 ? 1u << 28 : 0) | (x <= -41 ? 1u << 29 : 0) | (y >= 41 ? 1u << 30 : 0) |
         (y <= -41 ? 1u << 31 : 0);
}

// "@ open /<name>" or "@ romfs /<path>", [p, end): the name 1 to 255 characters of letters,
// digits, '_', '-', '.' and (romfs) '/', starting with '/'. The open name is one name in the
// archive's root, as OpenFile takes it (ipc_fs.cpp); the RomFS path is looked up later
// (hid_input_script_resolve), once --romfs is known.
bool script_anchor(const char* p, const char* end, Anchor* a) {
  const size_t n = size_t(end - p);
  size_t at = 0;
  if (n > 7 && memcmp(p, "@ open ", 7) == 0) {
    a->kind = AnchorKind::open, at = 7;
  } else if (n > 8 && memcmp(p, "@ romfs ", 8) == 0) {
    a->kind = AnchorKind::romfs, at = 8;
  } else {
    return false;
  }
  const size_t length = n - at;
  if (length < 2 || length >= sizeof a->name || p[at] != '/') return false;
  for (size_t i = 1; i < length; ++i) {
    const char c = p[at + i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '_' || c == '-' || c == '.' || (c == '/' && a->kind == AnchorKind::romfs);
    if (!ok || (c == '/' && p[at + i - 1] == '/')) return false;
  }
  if (p[n - 1] == '/') return false;
  memcpy(a->name, p + at, length);
  a->name[length] = 0;
  a->frame = 0;
  a->begin = a->end = 0;
  return true;
}

void anchor_seen(const char* what) {
  Anchor& a = g_anchors[g_anchor_next];
  a.frame = g_frame_now;
  fprintf(stderr, "guest: input anchor %u %s %s at frame %u\n", unsigned(g_anchor_next + 1), what,
          a.name, unsigned(a.frame));
  ++g_anchor_next;
}

// The anchor watched now, of this kind; null when there is none: every anchor seen, or the
// lines before the next one are not all held yet.
const Anchor* anchor_watched(AnchorKind kind) {
  if (g_anchor_next == g_anchor_count) return nullptr;
  const Anchor& a = g_anchors[g_anchor_next];
  return a.kind == kind && g_script_next >= a.first_line ? &a : nullptr;
}

// events[n] = event, within the caller's kHidFrameEvents (hid_input_frame): n + 1.
uint32_t put_event(KObject** events, uint32_t n, KObject* event) {
  if (n >= kHidFrameEvents)
    hle_stop("HID: more than %u events to signal at one VBlank pair", unsigned(kHidFrameEvents));
  events[n] = event;
  return n + 1;
}

}  // namespace

void hid_input_open_seen(const char* name) {
  const Anchor* a = anchor_watched(AnchorKind::open);
  if (a != nullptr && strcmp(a->name, name) == 0) anchor_seen("open");
}

void hid_input_romfs_read_seen(uint64_t offset, uint64_t size) {
  const Anchor* a = anchor_watched(AnchorKind::romfs);
  if (a != nullptr && size != 0 && offset < a->end && a->begin < offset + size)
    anchor_seen("romfs");
}

void hid_input_report_unseen() {
  if (g_anchor_next == g_anchor_count) return;
  const Anchor& a = g_anchors[g_anchor_next];
  fprintf(stderr, "guest: input anchor %u %s %s never seen; %u script lines not held\n",
          unsigned(g_anchor_next + 1), a.kind == AnchorKind::open ? "open" : "romfs", a.name,
          unsigned(g_script_count - g_script_next));
}

bool hid_input_script_resolve(const char** why) {
  // Without --romfs the game cannot read the RomFS (OpenFileDirectly stops), so such an anchor
  // can never be seen: nothing to look up.
  if (!fs_romfs_given()) return true;
  for (uint32_t k = 0; k < g_anchor_count; ++k) {
    Anchor& a = g_anchors[k];
    if (a.kind != AnchorKind::romfs) continue;
    uint64_t size = 0;
    if (!fs_romfs_file(a.name, &a.begin, &size, why)) return false;
    a.end = a.begin + size;
  }
  return true;
}

bool hid_input_script_set(const char* path, const char** why) {
  *why = "cannot read the file, or it is not smaller than 16777216 bytes";
  char* text = static_cast<char*>(malloc(kScriptMax));
  if (text == nullptr) return false;
  const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) {
    free(text);
    return false;
  }
  size_t size = 0;
  for (;;) {
    const ssize_t n = read(fd, text + size, kScriptMax - size);
    if (n < 0) size = kScriptMax;   // a read error refuses the file, as one too large
    if (n <= 0 || (size += size_t(n)) == kScriptMax) break;
  }
  close(fd);
  if (size >= kScriptMax) {
    free(text);
    return false;
  }
  // At most one line per line break, and one after the last.
  // One Anchor per "@" line, not per line.
  size_t lines = 1, anchors = 0;
  for (size_t i = 0; i < size; ++i) {
    lines += text[i] == '\n';
    anchors += text[i] == '@' && (i == 0 || text[i - 1] == '\n');
  }
  g_script = static_cast<ScriptLine*>(malloc(lines * sizeof(ScriptLine)));
  g_anchors = static_cast<Anchor*>(malloc((anchors + 1) * sizeof(Anchor)));
  if (g_script == nullptr || g_anchors == nullptr) {
    free(text);
    return false;
  }
  // Lines end with '\n'; empty lines and lines that start with '#' are skipped. Up to the first
  // anchor a line's frame is absolute ("<frame>"), after one it counts from it ("+<frames>").
  for (const char* p = text; p < text + size;) {
    const char* end = static_cast<const char*>(memchr(p, '\n', size_t(text + size - p)));
    if (end == nullptr) end = text + size;
    if (end != p && *p == '@') {
      *why = "an anchor is not \"@ open /<name>\" or \"@ romfs /<path>\"";
      Anchor& a = g_anchors[g_anchor_count];
      if (!script_anchor(p, end, &a)) return false;
      a.first_line = g_script_count;
      ++g_anchor_count;
    } else if (end != p && *p != '#') {
      *why = "a line is not \"<frame> <buttons>\" with rising frames, or \"+<frames> <buttons>\" "
             "after an anchor";
      const bool relative = *p == '+';
      uint32_t frame = 0, pad = 0, cpad = 0, touch_xy = 0, touch_down = 0;
      bool touch_part = false;
      if (relative != (g_anchor_count != 0) ||
          !script_line(p + relative, end, &frame, &pad, &cpad, &touch_xy, &touch_down,
                       &touch_part))
        return false;
      g_script_touch = g_script_touch || touch_part;
      // Rising within the anchor: the first line of an anchor may have any frame.
      const bool first = g_script_count == 0 ||
                         (g_anchor_count != 0 && g_anchors[g_anchor_count - 1].first_line == g_script_count);
      if (!first) {
        const ScriptLine& before = g_script[g_script_count - 1];
        if (frame <= before.frame) return false;
      }
      g_script[g_script_count++] = {frame, pad, cpad, g_anchor_count, touch_xy, touch_down};
    }
    p = end + 1;
  }
  free(text);
  *why = "the script has no line, or ends with an anchor";
  return g_script_count != 0 &&
         (g_anchor_count == 0 || g_anchors[g_anchor_count - 1].first_line != g_script_count);
}

// The per-frame HID update at a VBlank pair, called by threads.cpp with the scheduler's lock held
// and no guest thread running. With no mapped shared block it writes nothing and returns no
// event. With a script it writes the PAD section and, when the script has a touch part, the touch
// section, and returns the PAD and touch events (0 and 1). With the accelerometer or the
// gyroscope enabled it also writes that sensor's update and returns its event, in that order.
// Without a script it writes no PAD or touch section.
uint32_t hid_input_frame(uint32_t frame, uint64_t ticks, KObject** events) {
  g_frame_now = frame;
  if (g_shared == nullptr || g_shared->b == 0) return 0;
  uint32_t n = 0;
  uint32_t touch_xy = 0, touch_down = 0;
  if (g_script_count != 0) {
    // A line is due at its frame; an anchor's line at the anchor's frame plus its own, once the
    // anchor was seen (both at most 999999999: the sum fits).
    for (; g_script_next < g_script_count; ++g_script_next) {
      const ScriptLine& line = g_script[g_script_next];
      if (line.anchor != 0 && line.anchor > g_anchor_next) break;   // not seen yet
      const uint32_t due = line.frame + (line.anchor != 0 ? g_anchors[line.anchor - 1].frame : 0);
      if (due > frame) break;
      g_pad = line.pad;
      g_cpad = line.cpad;
      g_script_touch_xy = line.touch_xy;
      g_script_touch_down = line.touch_down;
    }
    touch_xy = g_script_touch_xy, touch_down = g_script_touch_down;
  }
  const bool script = g_script_count != 0;
  if (!script && !g_accel_on && !g_gyro_on) return n;
  uint8_t* block = reinterpret_cast<uint8_t*>(g_shared->b);
  if (mprotect(block, kSharedSize, PROT_READ | PROT_WRITE) != 0)
    hle_stop("HID input: mprotect");
  if (script) {
    // HID Shared Memory, offset 0: +0 the tick of this update, +8 the one before, +0x10 the index
    // of the entry written last, +0x1C the current PAD state (the buttons only: bits 28-31 "only
    // apply to the PAD fields in the array entries"), +0x20 the raw circle pad (left 0: the page
    // gives no format for it); the entries of 0x10 bytes at +0x28, index
    // 0 first, then 1, ..., 7, then 0 again: the PAD state with the circle pad's direction bits,
    // the bits that went 0 to 1 and those that went 1 to 0 since the last update, and the circle
    // pad, "the low s16 is the X coordinate, the high s16 is the Y coordinate", centred 0.
    // The game maps the block read-only (docs/titles/msr.md, section 12): it is made writable
    // here, while no guest thread runs, and read-only again before any does.
    const uint32_t index = g_pad_updates++ % 8;
    const uint32_t pad = g_pad | cpad_bits(g_cpad), last = g_entry_pad;
    const uint32_t entry[4] = {pad, pad & ~last, last & ~pad, g_cpad};
    g_entry_pad = pad;
    memcpy(block + 0x8, block, 8);
    memcpy(block, &ticks, 8);
    memcpy(block + 0x28 + 0x10 * index, entry, sizeof entry);
    memcpy(block + 0x10, &index, 4);
    memcpy(block + 0x1C, &g_pad, 4);
    if (g_script_touch) {
      // HID Shared Memory, offset 0xA8, the touch screen: +0 the tick of this update, +8 the one
      // before, +0x10 the index of the entry written last, +0x18 the raw entry (left 0: the page
      // gives no format for it), the entries of 8 bytes
      // at +0x20, index 0 to 7 as for the PAD: X (u16), Y (u16), at +4 the u8 "0x1 indicates
      // that this entry contains actual data"; "all-zero when the touch-screen is not being
      // touched".
      uint8_t* touch = block + 0xA8;
      uint8_t item[8] = {};
      if (touch_down != 0) {
        memcpy(item, &touch_xy, 4);   // X in bits 0-15, Y in 16-31: the entry's +0 and +2
        item[4] = 1;
      }
      memcpy(touch + 0x8, touch, 8);
      memcpy(touch, &ticks, 8);
      memcpy(touch + 0x20 + 8 * index, item, 8);
      memcpy(touch + 0x10, &index, 4);
    }
  }
  if (g_accel_on) {
    // HID Shared Memory, offset 0x108 (layout in docs/titles/msr.md, section 12): +0 the tick
    // of this update, +8 the one before, +0x10 the index of the entry written last, +0x20 eight
    // entries of three s16 (X, Y, Z), zero without an accelerometer (3dbrew "HID Shared
    // Memory", https://www.3dbrew.org/wiki/HID_Shared_Memory).
    uint8_t* accel = block + 0x108;
    const uint32_t index = g_accel_updates++ % 8;
    memcpy(accel + 0x8, accel, 8);
    memcpy(accel, &ticks, 8);
    const int16_t zero[3] = {};
    memcpy(accel + 0x20 + 6 * index, zero, 6);
    memcpy(accel + 0x10, &index, 4);
  }
  if (g_gyro_on) {
    // HID Shared Memory, offset 0x158 (layout in docs/titles/msr.md, section 12): +0 the tick
    // of the write of entry 0, +8 the one before, +0x10 the index of the entry written last,
    // +0x20 32 entries of three s16; with no turn each frame writes two zero entries (3dbrew
    // "HID Shared Memory", https://www.3dbrew.org/wiki/HID_Shared_Memory).
    uint8_t* gyro = block + 0x158;
    const int16_t zero[3] = {};
    uint32_t index = 0;
    for (int i = 0; i < 2; ++i) {
      index = g_gyro_entries++ % 32;
      if (index == 0) {
        memcpy(gyro + 0x8, gyro, 8);
        memcpy(gyro, &ticks, 8);
      }
      memcpy(gyro + 0x20 + 6 * index, zero, 6);
    }
    memcpy(gyro + 0x10, &index, 4);
  }
  if (mprotect(block, kSharedSize, PROT_READ) != 0) hle_stop("HID input: mprotect");
  if (script) {
    // "HID:GetIPCHandles": the first two events are each "signaled by HID-module, when the
    // sharedmem +0(PAD/circle-pad)/+0xA8(touch-screen) region was updated".
    n = put_event(events, n, g_events[0]);
    n = put_event(events, n, g_events[1]);
  }
  if (g_accel_on) n = put_event(events, n, g_events[2]);
  if (g_gyro_on) n = put_event(events, n, g_events[3]);
  return n;
}

void hid_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x000A0000: {  // GetIPCHandles (3dbrew "HID:GetIPCHandles",
                        // https://www.3dbrew.org/wiki/HID:GetIPCHandles): no request words;
                        // header, result, the shared memory block and five events. Word 2 is
                        // the copy descriptor 0x14000000: ((6 - 1) << 26), six handles copied
                        // (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC).
      if (g_shared != nullptr) hle_stop("GetIPCHandles twice");
      g_shared = object_new(ObjKind::memory_block);
      g_shared->a = kSharedSize;
      // The game's GetIPCHandles caller maps the block with permission 1, read-only
      // (docs/titles/msr.md, section 12); KObject::c = 1.
      g_shared->c = 1;
      object_retain(g_shared);
      cmd[0] = ipc_header(0xA, 1, 7);
      cmd[1] = 0;
      cmd[2] = 0x14000000;
      cmd[3] = handle_open(g_shared);
      for (int i = 0; i < 5; ++i) {
        g_events[i] = object_new(ObjKind::event);
        // ASSUMPTION: the events are clear ONESHOT events; the saved page names only what
        // signals them; flips if a saved page or the game shows another reset type or state.
        g_events[i]->a = kResetOneshot;
        object_retain(g_events[i]);
        cmd[4 + i] = handle_open(g_events[i]);
      }
      return;
    }
    case 0x00110000:  // EnableAccelerometer (3dbrew "HID:EnableAccelerometer",
                      // https://www.3dbrew.org/wiki/HID:EnableAccelerometer): no request words;
                      // header and result.
      g_accel_on = true;
      cmd[0] = ipc_header(0x11, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00120000:  // DisableAccelerometer (3dbrew "HID:DisableAccelerometer",
                      // https://www.3dbrew.org/wiki/HID:DisableAccelerometer)
      g_accel_on = false;
      cmd[0] = ipc_header(0x12, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00130000:  // EnableGyroscopeLow (3dbrew "HID:EnableGyroscopeLow",
                      // https://www.3dbrew.org/wiki/HID:EnableGyroscopeLow)
      g_gyro_on = true;
      for (double& r : g_gyro_carry) r = 0;
      cmd[0] = ipc_header(0x13, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00140000:  // DisableGyroscopeLow (3dbrew "HID:DisableGyroscopeLow",
                      // https://www.3dbrew.org/wiki/HID:DisableGyroscopeLow)
      g_gyro_on = false;
      cmd[0] = ipc_header(0x14, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00150000:  // GetGyroscopeLowRawToDpsCoefficient, no request words; header, result,
                      // word 2 the float coefficient.
      cmd[0] = ipc_header(0x15, 2, 0);
      cmd[1] = 0;
      memcpy(&cmd[2], &kRawToDpsBits, 4);
      return;
    case 0x00160000:  // GetGyroscopeLowCalibrateParam, no request words; header, result, words
                      // 2-6 the parameters.
      cmd[0] = ipc_header(0x16, 6, 0);
      cmd[1] = 0;
      memcpy(&cmd[2], kCalibrate, sizeof kCalibrate);
      return;
    default:
      hle_stop("service hid:USER command 0x%08x", unsigned(cmd[0]));
  }
}
