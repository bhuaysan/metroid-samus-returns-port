// The in-game menu: what the player sees when the menu key - on the RG DS Plus the joypad's
// BTN_MODE, the key with Anbernic's mark - is pressed in play. The game stands still behind it
// (the app stops reading frames while the menu is open; the guest waits on the full frame queue
// as in a pause); the top screen keeps its last picture, dimmed, under a status line, and the
// bottom screen shows the list.
//
// This file is the menu without the run: its state, what a key does to it, its settings and
// their file, and its picture as pixels. Pure and single-threaded (the render thread's), so the
// host test goes through it key by key (tests/app/t_menu.cpp). What an entry does to the run - a
// savestate, a screenshot, the end - is the caller's, told by the Action a key returns.
#ifndef APP_JNI_MENU_H
#define APP_JNI_MENU_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../linux/text.h"
#include "title.h"

namespace menu {

enum Key : int { kKeyUp, kKeyDown, kKeyLeft, kKeyRight, kKeyAccept, kKeyBack, kKeyToggle, kKeys };
// What the run does after a key: nothing, draw the menu again, close it, save or load the
// state of State::slot (the menu closes: the guest must run to answer), write a screenshot,
// end the run, or take State::set and State::brightness as they now are.
enum Action : int { kNone, kRedraw, kClose, kSave, kLoad, kShot, kQuit, kSetting };
enum Item : int {
  kResume, kSaveState, kLoadState, kRender, kCounter, kBrightness, kDeadZone, kLanguage,
  kScreenshot, kInfo, kQuitGame, kItems
};

constexpr int kSlots = 4;  // savestates <states>/slot1 .. slot4; the chords keep <states>/quick

// The sizes the top screen can be rendered at: the default (800x480 and 640x480, scaled onto the
// panels), the 1024x576 render target and the panels' own 1024x768. They are the RG DS Plus's: its
// panels are 1024x768. A choice takes effect at the next start (the render targets are made once a
// run).
struct Render {
  const char* name;
  int native;     // the option selecting the native panel size
  int render[4];  // the top/bottom render sizes
  bool costs;     // it can show fewer pictures a second: hint() says so
};
constexpr int kRenders = 3;
constexpr Render kRenderList[kRenders] = {
    {"800x480", -1, {0, 0, 0, 0}, false},
    {"1024x576", 1, {1024, 576, 640, 480}, true},
    {"1024x768", 1, {0, 0, 0, 0}, true},
};

// The game's language: cfg:u's language byte (runtime/guest/title.cpp: 1 EN, 2 FR, 3 DE, 4 IT,
// 5 ES, 8 NL; docs/titles/msr.md section 9), 0 Auto - what the platform passes (Android: the
// builder's choice, else the device's language). The game asks once, at its start, so a choice
// applies at the next start. Which languages the title offers is title.cpp's row again
// (tests/app/t_menu.cpp compares the two): EUR has EN, FR, DE, IT, ES and NL, and this title has
// only that row.
constexpr int kLanguageMax = 8;
// The language byte values the game offers, plus 0 Auto; 6 and 7 are not accepted.
inline bool language_offered(int v) { return (v >= 0 && v <= 5) || v == 8; }
inline const char* language_name(int v) {
  static const char* const names[kLanguageMax + 1] = {"Auto",   "English", "French", "German",
                                                      "Italian", "Spanish", "",      "",
                                                      "Dutch"};
  return language_offered(v) ? names[v] : "";
}
// The code the guest's --language takes for byte v (1..5, 8); "" for Auto or anything else.
inline const char* language_code(int v) {
  static const char* const codes[kLanguageMax + 1] = {"", "en", "fr", "de", "it", "es", "", "", "nl"};
  return language_offered(v) ? codes[v] : "";
}
// The languages the title of cfg region `region` offers, in the order the menu steps through them;
// 0 for a region not known. This title's only row is EUR (region 2).
inline int languages(int region, const int** list) {
  static const int kEur[] = {1, 2, 3, 4, 5, 8};
  *list = region == 2 ? kEur : nullptr;
  return region == 2 ? 6 : 0;
}
// The byte the game of `region` answers for the code `code` (the guest's --language): the
// region's own for a language it offers, else 1 English, as title_language does.
inline int language_of(int region, const char* code) {
  const int* list;
  const int n = languages(region, &list);
  for (int i = 0; i < n && code != nullptr; ++i)
    if (strcmp(language_code(list[i]), code) == 0) return list[i];
  return 1;
}
// The cfg region of the guest's title line: the text after "guest: title " is Title::name
// (runtime/guest/title.cpp). This title's one row is EUR with cfg region 2; -1 for nothing or an
// unknown line.
inline int region_of_title(const char* line) {
  if (line == nullptr) return -1;
  const Title* t = title_by_option("eur");
  return t != nullptr && strcmp(line, t->name) == 0 ? int(t->cfg_region) : -1;
}

// The settings the menu keeps from one start to the next, in <files>/settings.txt.
struct Settings {
  int render = 0;      // index into kRenderList
  int counter = 0;     // the counter of new pictures a second shown
  int dead_zone = 10;  // the stick's dead zone in percent of its range (input.h): 0..30 by 5
  int language = 0;    // the game's language at the next start (language_name): 0 Auto, 1..5, 8
};
constexpr int kDeadZoneMax = 30, kDeadZoneStep = 5;
constexpr int kBrightnessMin = 5, kBrightnessStep = 5;

// "name=value" lines; an unknown name or a value out of range leaves the default.
inline void parse(const char* text, Settings* s) {
  *s = Settings();
  for (const char* p = text; p != nullptr && *p != '\0';) {
    char name[16];
    int v = 0;
    if (sscanf(p, "%15[a-z_]=%d", name, &v) == 2) {
      if (strcmp(name, "render") == 0 && v >= 0 && v < kRenders) s->render = v;
      else if (strcmp(name, "counter") == 0 && (v == 0 || v == 1)) s->counter = v;
      else if (strcmp(name, "dead_zone") == 0 && v >= 0 && v <= kDeadZoneMax && v % kDeadZoneStep == 0)
        s->dead_zone = v;
      else if (strcmp(name, "language") == 0 && language_offered(v)) s->language = v;
    }
    p = strchr(p, '\n');
    if (p != nullptr) ++p;
  }
}
inline void format(const Settings& s, char* out, size_t size) {
  snprintf(out, size, "render=%d\ncounter=%d\ndead_zone=%d\nlanguage=%d\n", s.render, s.counter,
           s.dead_zone, s.language);
}
// False when the file is not there or cannot be read; *s is then the defaults.
inline bool load(const char* path, Settings* s) {
  *s = Settings();
  FILE* f = fopen(path, "r");
  if (f == nullptr) return false;
  char text[512];
  const size_t n = fread(text, 1, sizeof text - 1, f);
  fclose(f);
  text[n] = '\0';
  parse(text, s);
  return true;
}
// Written beside and renamed into place, so a cut write leaves the old file.
inline bool save(const char* path, const Settings& s) {
  char tmp[1300], text[160];
  if (size_t(snprintf(tmp, sizeof tmp, "%s.tmp", path)) >= sizeof tmp) return false;
  format(s, text, sizeof text);
  FILE* f = fopen(tmp, "w");
  if (f == nullptr) return false;
  const bool ok = fputs(text, f) >= 0;
  return (fclose(f) == 0) && ok && rename(tmp, path) == 0;
}

struct State {
  bool open = false;
  int page = 0;  // 0 the list, 1 the info page
  int sel = kResume;
  int slot = 1;  // 1..kSlots
  Settings set;
  int brightness = -1;   // the panels' brightness in percent; -1: the platform has none
  bool sizes = true;     // the platform takes Settings::render at its start (Android: the APK's own)
  bool confirm = false;  // "Quit game" was chosen once: the next A ends the run
  int region = -1;       // the game's cfg region (languages()); -1 until the guest's title line
  char message[64] = ""; // one line for the player on the top screen ("" none)
};

inline void say(State& s, const char* text) { snprintf(s.message, sizeof s.message, "%s", text); }

inline int step(int v, int by, int lo, int hi) {
  v += by;
  return v < lo ? lo : v > hi ? hi : v;
}

// The next language of the game's region after s.set.language, by d (+1 or -1): Auto, then the
// region's in languages() order, wrapping. False when the region offers no choice.
inline bool step_language(State& s, int d) {
  const int* list;
  const int n = languages(s.region, &list);
  if (n == 0) return false;
  int at = 0;  // 0 Auto, i + 1 list[i]; a value the region does not offer counts as Auto
  for (int i = 0; i < n; ++i)
    if (list[i] == s.set.language) at = i + 1;
  at = (at + n + 1 + d) % (n + 1);
  s.set.language = at == 0 ? 0 : list[at - 1];
  return true;
}

// One key. The menu is open; kKeyToggle and B close it.
inline Action key(State& s, Key k) {
  if (k == kKeyToggle) return kClose;
  if (s.page == 1) {
    if (k == kKeyAccept || k == kKeyBack) {
      s.page = 0;
      return kRedraw;
    }
    return kNone;
  }
  const bool was_confirm = s.confirm;
  s.confirm = false;
  if (k != kKeyAccept || s.sel != kQuitGame) s.message[0] = '\0';
  switch (k) {
    case kKeyUp:
      s.sel = (s.sel + kItems - 1) % kItems;
      return kRedraw;
    case kKeyDown:
      s.sel = (s.sel + 1) % kItems;
      return kRedraw;
    case kKeyBack:
      return kClose;
    case kKeyLeft:
    case kKeyRight: {
      const int d = k == kKeyRight ? 1 : -1;
      switch (s.sel) {
        case kSaveState:
        case kLoadState:
          s.slot = (s.slot - 1 + kSlots + d) % kSlots + 1;
          return kRedraw;
        case kRender:
          if (!s.sizes) return kNone;
          s.set.render = (s.set.render + kRenders + d) % kRenders;
          return kSetting;
        case kCounter:
          s.set.counter ^= 1;
          return kSetting;
        case kBrightness:
          if (s.brightness < 0) return kNone;
          s.brightness = step(s.brightness, d * kBrightnessStep, kBrightnessMin, 100);
          return kSetting;
        case kDeadZone:
          s.set.dead_zone = step(s.set.dead_zone, d * kDeadZoneStep, 0, kDeadZoneMax);
          return kSetting;
        case kLanguage:
          return step_language(s, d) ? kSetting : kNone;
        default:
          return was_confirm ? kRedraw : kNone;
      }
    }
    case kKeyAccept:
      switch (s.sel) {
        case kResume: return kClose;
        case kSaveState: return kSave;
        case kLoadState: return kLoad;
        case kCounter:
          s.set.counter ^= 1;
          return kSetting;
        case kLanguage: return step_language(s, 1) ? kSetting : kNone;
        case kScreenshot: return kShot;
        case kInfo:
          s.page = 1;
          return kRedraw;
        case kQuitGame:
          if (was_confirm) return kQuit;
          s.confirm = true;
          say(s, "Press A again to quit. Save first.");
          return kRedraw;
        default: return kNone;
      }
    default:
      return kNone;
  }
}

// What the run tells the menu's picture.
constexpr int kInfoLines = 10, kInfoCols = 48;
struct View {
  char clock[8] = "";            // "12:41"; "" when the time is not known
  int battery = -1;              // percent; -1: none
  char slot[kSlots][20] = {};    // when each slot was saved ("12-14 12:31"); "" empty
  int render_now = 0;            // the kRenderList entry this run renders at; -1: none of them
  int language_now = 0;          // Settings::language as this run started with it
  int language_auto = 1;         // the language Auto gives this run (language_of the platform's)
  char info[kInfoLines][kInfoCols] = {};
};

// --- The picture: RGBA8 pixels, row 0 the top, each pixel R, G, B, A in memory order. --------
constexpr uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a = 255) {
  return r | g << 8 | b << 16 | a << 24;
}
constexpr uint32_t kText = rgba(240, 240, 235), kValue = rgba(170, 180, 195),
                   kDim = rgba(0, 0, 0, 130), kBar = rgba(10, 12, 18, 225),
                   kPanel = rgba(14, 17, 26, 240), kLine = rgba(60, 66, 80, 255),
                   kChosen = rgba(40, 92, 170, 255), kDanger = rgba(235, 110, 100),
                   kHint = rgba(140, 148, 160);

struct Canvas {
  uint32_t* px;
  int w, h;
};
inline void fill(const Canvas& c, int x, int y, int w, int h, uint32_t colour) {
  for (int j = y < 0 ? 0 : y; j < y + h && j < c.h; ++j)
    for (int i = x < 0 ? 0 : x; i < x + w && i < c.w; ++i) c.px[j * c.w + i] = colour;
}
// `s` at (x, y), its glyphs' top left, each font pixel a scale x scale square.
inline void print(const Canvas& c, int x, int y, int scale, const char* s, uint32_t colour) {
  for (; *s != '\0'; ++s, x += text::kCellW * scale) {
    const uint8_t* g = text::glyph(static_cast<unsigned char>(*s));
    for (int r = 0; r < text::kGlyphH; ++r)
      for (int b = 0; b < text::kGlyphW; ++b)
        if ((g[r] >> (text::kGlyphW - 1 - b) & 1) != 0)
          fill(c, x + b * scale, y + r * scale, scale, scale, colour);
  }
}
inline int width(const char* s, int scale) { return int(strlen(s)) * text::kCellW * scale; }

// The glyph scale and the row height of a canvas: 2 and 28 pixels on the RG DS Plus's 512x384
// (half a 1024x768 panel: 40 characters a line between the margins, 13 rows), 1 and 14 on a 320x240 canvas.
inline int scale_of(const Canvas& c) { return c.h >= 384 ? 2 : 1; }
inline int row_of(const Canvas& c) { return 14 * scale_of(c); }

inline const char* label(int item) {
  static const char* const names[kItems] = {
      "Resume", "Save state", "Load state", "Top screen size", "Frame counter", "Brightness",
      "Stick dead zone", "Game language", "Screenshot", "Info", "Quit game"};
  return item >= 0 && item < kItems ? names[item] : "";
}
inline void value(const State& s, const View& v, int item, char* out, size_t size) {
  out[0] = '\0';
  switch (item) {
    case kSaveState:
    case kLoadState: {
      const char* at = v.slot[s.slot - 1];
      snprintf(out, size, "< Slot %d: %s >", s.slot, at[0] != '\0' ? at : "empty");
      break;
    }
    case kRender:
      if (!s.sizes) snprintf(out, size, "not available");
      else snprintf(out, size, "< %s >", kRenderList[s.set.render].name);
      break;
    case kCounter: snprintf(out, size, "< %s >", s.set.counter ? "on" : "off"); break;
    case kBrightness:
      if (s.brightness < 0) snprintf(out, size, "not available");
      else snprintf(out, size, "< %d %% >", s.brightness);
      break;
    case kDeadZone: snprintf(out, size, "< %d %% >", s.set.dead_zone); break;
    case kLanguage: {
      const int* list;
      if (s.region < 0) snprintf(out, size, "not known yet");
      else if (languages(s.region, &list) == 0) snprintf(out, size, "not available");
      else if (s.set.language == 0) snprintf(out, size, "< Auto: %s >", language_name(v.language_auto));
      else snprintf(out, size, "< %s >", language_name(s.set.language));
      break;
    }
    default: break;
  }
}
inline const char* hint(const State& s, const View& v) {
  if (s.page == 1) return "A or B: back";
  switch (s.sel) {
    case kLoadState: return "A: load. The game restarts from it.";
    case kSaveState: return "A: save   Left/Right: slot";
    case kRender:
      if (!s.sizes) return "Set in this build's own settings.";
      if (s.set.render != v.render_now)
        return kRenderList[s.set.render].costs ? "At the next start. Can cost speed."
                                               : "Applies at the next start.";
      return kRenderList[s.set.render].costs ? "This size can cost speed."
                                             : "Larger sizes can cost speed.";
    case kBrightness:
      return s.brightness < 0 ? "Set it in the system's quick settings."
                              : "D-pad: choose   A: select   B: back";
    case kLanguage: {
      const int* list;
      if (s.region < 0) return "Known once the game has started.";
      if (languages(s.region, &list) == 0) return "This title has no language choice.";
      return s.set.language != v.language_now ? "Applies at the next start."
                                              : "The language of the game's text.";
    }
    case kScreenshot: return "A: both screens into one picture";
    default: return "D-pad: choose   A: select   B: back";
  }
}

// The top screen's overlay: the picture under it dimmed, the status line, the message.
inline void paint_top(const State& s, const View& v, const Canvas& c) {
  const int k = scale_of(c), row = row_of(c), pad = 4 * k;
  fill(c, 0, 0, c.w, c.h, kDim);
  fill(c, 0, 0, c.w, row, kBar);
  print(c, pad, (row - text::kGlyphH * k) / 2 + k, k, "Paused", kText);
  char right[48] = "";
  if (v.battery >= 0 && v.clock[0] != '\0') snprintf(right, sizeof right, "%s   Battery %d %%", v.clock, v.battery);
  else if (v.battery >= 0) snprintf(right, sizeof right, "Battery %d %%", v.battery);
  else snprintf(right, sizeof right, "%s", v.clock);
  print(c, c.w - pad - width(right, k), (row - text::kGlyphH * k) / 2 + k, k, right, kValue);
  if (s.message[0] != '\0') {
    fill(c, 0, c.h - row, c.w, row, kBar);
    print(c, pad, c.h - row + (row - text::kGlyphH * k) / 2 + k, k, s.message, kText);
  }
}
// The bottom screen: the list, or the info page.
inline void paint_bottom(const State& s, const View& v, const Canvas& c) {
  const int k = scale_of(c), row = row_of(c), pad = 6 * k, up = (row - text::kGlyphH * k) / 2 + k;
  fill(c, 0, 0, c.w, c.h, kPanel);
  if (s.page == 1) {
    for (int i = 0; i < kInfoLines; ++i) print(c, pad, 2 * k + i * row + up, k, v.info[i], kText);
  } else {
    for (int i = 0; i < kItems; ++i) {
      const int y = 2 * k + i * row;
      if (i == s.sel) fill(c, 0, y, c.w, row, kChosen);
      else if (i > 0) fill(c, pad, y, c.w - 2 * pad, 1, kLine);
      print(c, pad, y + up, k, label(i), i == kQuitGame && i != s.sel ? kDanger : kText);
      char val[48];
      value(s, v, i, val, sizeof val);
      print(c, c.w - pad - width(val, k), y + up, k, val, i == s.sel ? kText : kValue);
    }
  }
  fill(c, 0, c.h - row, c.w, 1, kLine);
  print(c, pad, c.h - row + up, k, hint(s, v), kHint);
}
// A line for the player over the running game (a savestate's answer): a bar at the top screen's
// lower edge, the rest of the canvas clear.
inline void paint_toast(const char* line, const Canvas& c) {
  const int k = scale_of(c), row = row_of(c);
  fill(c, 0, 0, c.w, c.h, rgba(0, 0, 0, 0));
  fill(c, 0, c.h - row, c.w, row, kBar);
  print(c, 4 * k, c.h - row + (row - text::kGlyphH * k) / 2 + k, k, line, kText);
}

}  // namespace menu

#endif  // APP_JNI_MENU_H
