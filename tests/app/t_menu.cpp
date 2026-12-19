// The in-game menu without the run (app/jni/menu.h), key by key, its settings file, its picture,
// and the screenshot's PNG (app/jni/png_store.h) read back. Prints "PASS menu" or each failure.
// Usage: t_menu <scratch dir>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "menu.h"
#include "png_store.h"
#include "title.h"

namespace {
int failures = 0;
void expect(bool ok, int line, const char* what) {
  if (ok) return;
  printf("FAIL line %d: %s\n", line, what);
  ++failures;
}
#define EXPECT(c) expect((c), __LINE__, #c)

menu::State opened() {
  menu::State s;
  s.open = true;
  s.brightness = 15;
  return s;
}
// `n` presses of `k`; the last one's action.
menu::Action press(menu::State& s, menu::Key k, int n = 1) {
  menu::Action a = menu::kNone;
  for (int i = 0; i < n; ++i) a = menu::key(s, k);
  return a;
}
uint32_t be32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
int count(const menu::Canvas& c, uint32_t colour) {
  int n = 0;
  for (int i = 0; i < c.w * c.h; ++i) n += c.px[i] == colour ? 1 : 0;
  return n;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  using namespace menu;
  {  // the list: starts at Resume, wraps both ways
    State s = opened();
    EXPECT(s.sel == kResume);
    EXPECT(press(s, kKeyUp) == kRedraw && s.sel == kQuitGame);
    EXPECT(press(s, kKeyDown) == kRedraw && s.sel == kResume);
    EXPECT(press(s, kKeyDown, kItems) == kRedraw && s.sel == kResume);
  }
  {  // closing: Resume's A, B anywhere, the menu key anywhere, also on the info page
    State s = opened();
    EXPECT(press(s, kKeyAccept) == kClose);
    press(s, kKeyDown, 3);
    EXPECT(press(s, kKeyBack) == kClose);
    EXPECT(press(s, kKeyToggle) == kClose);
    s.sel = kInfo;
    EXPECT(press(s, kKeyAccept) == kRedraw && s.page == 1);
    EXPECT(press(s, kKeyDown) == kNone && s.page == 1 && s.sel == kInfo);
    EXPECT(press(s, kKeyToggle) == kClose);
    EXPECT(press(s, kKeyBack) == kRedraw && s.page == 0);
  }
  {  // savestates: the slot is chosen with left and right on either entry, wraps 1..4
    State s = opened();
    s.sel = kSaveState;
    EXPECT(s.slot == 1);
    EXPECT(press(s, kKeyLeft) == kRedraw && s.slot == kSlots);
    EXPECT(press(s, kKeyRight) == kRedraw && s.slot == 1);
    EXPECT(press(s, kKeyRight, 2) == kRedraw && s.slot == 3);
    EXPECT(press(s, kKeyAccept) == kSave && s.slot == 3);
    s.sel = kLoadState;
    EXPECT(press(s, kKeyRight) == kRedraw && s.slot == 4);
    EXPECT(press(s, kKeyAccept) == kLoad && s.slot == 4);
  }
  {  // the settings: each change is told as kSetting; the ranges hold
    State s = opened();
    s.sel = kRender;
    EXPECT(press(s, kKeyRight) == kSetting && s.set.render == 1);
    EXPECT(press(s, kKeyRight, 2) == kSetting && s.set.render == 0);
    EXPECT(press(s, kKeyLeft) == kSetting && s.set.render == kRenders - 1);
    EXPECT(press(s, kKeyAccept) == kNone);
    s.sel = kCounter;
    EXPECT(press(s, kKeyRight) == kSetting && s.set.counter == 1);
    EXPECT(press(s, kKeyAccept) == kSetting && s.set.counter == 0);
    EXPECT(press(s, kKeyLeft) == kSetting && s.set.counter == 1);
    s.sel = kBrightness;
    EXPECT(press(s, kKeyRight) == kSetting && s.brightness == 20);
    EXPECT(press(s, kKeyLeft, 10) == kSetting && s.brightness == kBrightnessMin);
    EXPECT(press(s, kKeyRight, 30) == kSetting && s.brightness == 100);
    s.brightness = -1;  // a platform without it: nothing moves
    s.sizes = false;    // a platform that sets the size elsewhere: nothing moves either
    s.sel = kRender;
    const int render = s.set.render;
    EXPECT(press(s, kKeyRight) == kNone && s.set.render == render);
    s.sizes = true;
    s.sel = kBrightness;
    EXPECT(press(s, kKeyRight) == kNone && s.brightness == -1);
    s.sel = kDeadZone;
    EXPECT(s.set.dead_zone == 10);
    EXPECT(press(s, kKeyLeft, 5) == kSetting && s.set.dead_zone == 0);
    EXPECT(press(s, kKeyRight, 9) == kSetting && s.set.dead_zone == kDeadZoneMax);
  }
  {  // Quit game asks once: the second A ends the run, anything else takes the question back
    State s = opened();
    s.sel = kQuitGame;
    EXPECT(press(s, kKeyAccept) == kRedraw && s.confirm && s.message[0] != '\0');
    EXPECT(press(s, kKeyAccept) == kQuit);
    s = opened();
    s.sel = kQuitGame;
    press(s, kKeyAccept);
    EXPECT(press(s, kKeyUp) == kRedraw && !s.confirm && s.message[0] == '\0');
    press(s, kKeyDown);
    EXPECT(press(s, kKeyAccept) == kRedraw && s.confirm);  // asked again, not ended
    EXPECT(press(s, kKeyLeft) == kRedraw && !s.confirm);
    EXPECT(press(s, kKeyAccept) == kRedraw);
  }
  {  // the settings file: written, read back, an unknown name and a value out of range left out
    Settings a;
    a.render = 2, a.counter = 1, a.dead_zone = 25;
    char path[600];
    snprintf(path, sizeof path, "%s/settings.txt", argv[1]);
    EXPECT(save(path, a));
    Settings b;
    EXPECT(load(path, &b));
    EXPECT(b.render == 2 && b.counter == 1 && b.dead_zone == 25);
    EXPECT(b.language == 0);
    a.language = 3;
    EXPECT(save(path, a) && load(path, &b) && b.language == 3);
    // An unknown name (as "smooth" or "foo") and a value out of range are left out.
    parse("render=7\nsmooth=1\nfoo=1\ndead_zone=12\ncounter=1\nlanguage=6\n", &b);
    EXPECT(b.render == 0 && b.counter == 1 && b.dead_zone == 10 && b.language == 0);
    char text[200];
    format(b, text, sizeof text);
    EXPECT(strstr(text, "smooth") == nullptr);
    parse("language=7\n", &b);
    EXPECT(b.language == 0);
    for (int v : {0, 1, 2, 3, 4, 5, 8}) {
      char line[32];
      snprintf(line, sizeof line, "language=%d\n", v);
      parse(line, &b);
      EXPECT(b.language == v);
    }
    snprintf(path, sizeof path, "%s/none.txt", argv[1]);
    EXPECT(!load(path, &b) && b.render == 0 && b.dead_zone == 10);
  }
  {  // the game's language: offered only once the region is known, Auto then the row's six
    State s = opened();
    s.sel = kLanguage;
    EXPECT(press(s, kKeyRight) == kNone && s.set.language == 0);  // no title line yet
    s.region = 0;  // a region with no language choice offered
    EXPECT(press(s, kKeyRight) == kNone && press(s, kKeyAccept) == kNone && s.set.language == 0);
    s.region = 2;  // EUR: Auto, English, French, German, Italian, Spanish, Dutch, wrapping
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 1);
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 2);
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 3);
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 4);
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 5);
    EXPECT(press(s, kKeyAccept) == kSetting && s.set.language == 8);
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 0);
    EXPECT(press(s, kKeyLeft) == kSetting && s.set.language == 8);
    EXPECT(press(s, kKeyLeft) == kSetting && s.set.language == 5);
    s.set.language = 3;
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 4);
    // A value not offered counts as Auto before stepping.
    s.set.language = 6;
    EXPECT(press(s, kKeyRight) == kSetting && s.set.language == 1);
    // The guest's title line names the title; its EUR row's name gives cfg region 2.
    EXPECT(region_of_title("Samus Returns EUR") == 2 &&
           region_of_title("EUR language 3") == -1 &&
           region_of_title("Samus Returns") == -1 && region_of_title("") == -1 &&
           region_of_title(nullptr) == -1);
    EXPECT(language_of(2, "de") == 3 && language_of(2, "nl") == 8 &&
           language_of(1, "de") == 1 && language_of(2, "") == 1 && language_of(2, nullptr) == 1 &&
           language_of(0, "ja") == 1);
    EXPECT(strcmp(language_code(3), "de") == 0 && strcmp(language_code(8), "nl") == 0 &&
           language_code(0)[0] == '\0' && language_code(6)[0] == '\0' &&
           language_code(7)[0] == '\0');
    // The EUR list is title.cpp's row (runtime/guest/title.cpp), value and code alike.
    const Title* t = title_by_option("eur");
    EXPECT(t != nullptr && t->cfg_region == 2);
    if (t != nullptr) {
      const int* list;
      const int n = languages(2, &list);
      EXPECT(n == int(kTitleLanguages) && n == 6);
      const int want[6] = {1, 2, 3, 4, 5, 8};
      for (int i = 0; i < n && i < 6; ++i) {
        EXPECT(list[i] == want[i]);
        EXPECT(list[i] == int(t->languages[i].value) &&
               strcmp(language_code(list[i]), t->languages[i].code) == 0);
      }
      EXPECT(title_language(*t, nullptr) == 1);
      EXPECT(title_language(*t, "nl") == 8);
    }
    // What the entry says.
    View v;
    char val[48];
    s.region = -1;
    value(s, v, kLanguage, val, sizeof val);
    EXPECT(strcmp(val, "not known yet") == 0);
    s.region = 0;
    value(s, v, kLanguage, val, sizeof val);
    EXPECT(strcmp(val, "not available") == 0 &&
           strstr(hint(s, v), "language choice") != nullptr);
    s.region = 2, s.set.language = 0, v.language_auto = 4, v.language_now = 0;
    value(s, v, kLanguage, val, sizeof val);
    EXPECT(strcmp(val, "< Auto: Italian >") == 0 && strstr(hint(s, v), "next start") == nullptr);
    s.set.language = 3;
    value(s, v, kLanguage, val, sizeof val);
    EXPECT(strcmp(val, "< German >") == 0 && strstr(hint(s, v), "next start") != nullptr);
    s.set.language = 8;
    value(s, v, kLanguage, val, sizeof val);
    EXPECT(strcmp(val, "< Dutch >") == 0);
    v.language_auto = 8;
    s.set.language = 0;
    value(s, v, kLanguage, val, sizeof val);
    EXPECT(strcmp(val, "< Auto: Dutch >") == 0);
  }
  {  // the picture on the RG DS Plus's canvas (half of 1024x768): every line fits its 40 columns
    std::vector<uint32_t> a(512 * 384), b(512 * 384);
    const Canvas top{a.data(), 512, 384}, bottom{b.data(), 512, 384};
    EXPECT(scale_of(top) == 2 && row_of(top) == 28);
    const int cols = (512 - 2 * 6 * 2) / (text::kCellW * 2);
    State s = opened();
    View v;
    snprintf(v.clock, sizeof v.clock, "12:41");
    v.battery = 100;
    for (int i = 0; i < kSlots; ++i) snprintf(v.slot[i], sizeof v.slot[i], "12-14 12:31");
    for (int region = -1; region <= 2; ++region)
      for (int lang = 0; lang <= kLanguageMax; ++lang)
        for (int i = 0; i < kItems; ++i) {
          char val[48];
          s.sel = i, s.region = region, s.set.language = lang;
          value(s, v, i, val, sizeof val);
          EXPECT(int(strlen(label(i)) + strlen(val)) + 1 <= cols);
          EXPECT(int(strlen(hint(s, v))) <= cols);
        }
    s.region = -1, s.set.language = 0;
    // The size: every entry but the default says it can cost speed, chosen for the next start or
    // running already; a change says when it applies.
    s.sel = kRender;
    for (int now = -1; now < kRenders; ++now)
      for (int r = 0; r < kRenders; ++r) {
        s.set.render = r, v.render_now = now;
        const char* h = hint(s, v);
        EXPECT(int(strlen(h)) <= cols);
        EXPECT((strstr(h, "next start") != nullptr) == (r != now));
        EXPECT(kRenderList[r].costs == (r != 0));
        if (r != 0 || now == 0) EXPECT(strstr(h, "can cost speed") != nullptr || strstr(h, "Can cost speed") != nullptr);
      }
    s.set.render = 1, v.render_now = 0;
    EXPECT((kItems + 1) * row_of(bottom) + 2 * 2 <= bottom.h);  // the list and the hint line
    // The chosen row is one bar of the accent colour, as wide as the canvas.
    s.sel = kCounter;
    paint_bottom(s, v, bottom);
    EXPECT(count(bottom, kChosen) > 512 * 28 * 3 / 4 && count(bottom, kChosen) < 512 * 28);
    EXPECT(bottom.px[(2 * 2 + kCounter * 28 + 1) * 512] == kChosen);
    EXPECT(bottom.px[(2 * 2 + kBrightness * 28 + 5) * 512] == kPanel);
    EXPECT(count(bottom, kText) > 0 && count(bottom, kDanger) > 0);
    // The top: the game's picture shows through everywhere but the bars.
    say(s, "Slot 2 is empty.");
    paint_top(s, v, top);
    EXPECT(top.px[200 * 512 + 256] == kDim && (kDim >> 24) < 255);
    EXPECT(top.px[0] == kBar && top.px[383 * 512] == kBar);
    s.message[0] = '\0';
    paint_top(s, v, top);
    EXPECT(top.px[383 * 512] == kDim);
    // A toast: one bar at the lower edge, the rest clear.
    paint_toast("Saved: slot2", top);
    EXPECT(top.px[0] == 0 && top.px[200 * 512 + 256] == 0 && top.px[383 * 512] == kBar);
    // A small canvas (a 640x480 surface's half) draws at scale 1 and holds the list too.
    std::vector<uint32_t> sm(320 * 240);
    const Canvas small{sm.data(), 320, 240};
    EXPECT(scale_of(small) == 1 && (kItems + 1) * row_of(small) + 2 <= small.h);
    paint_bottom(s, v, small);
    EXPECT(count(small, kChosen) > 0);
  }
  {  // the PNG: the checksums' published values, then a file read back block by block
    EXPECT(png_store::crc32(0, reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);
    EXPECT(png_store::adler32(1, reinterpret_cast<const uint8_t*>("Wikipedia"), 9) == 0x11E60398u);
    const uint32_t w = 300, h = 100;  // 90100 bytes of scanlines: two stored blocks
    std::vector<uint8_t> rgb(w * h * 3);
    for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = uint8_t(i * 7 + i / 251);
    char path[600];
    snprintf(path, sizeof path, "%s/shot.png", argv[1]);
    EXPECT(png_store::write(path, rgb.data(), w, h));
    std::vector<uint8_t> f;
    if (FILE* in = fopen(path, "rb")) {
      uint8_t buf[4096];
      for (size_t n; (n = fread(buf, 1, sizeof buf, in)) > 0;) f.insert(f.end(), buf, buf + n);
      fclose(in);
    }
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    EXPECT(f.size() > 8 + 25 + 12 + 12 && memcmp(f.data(), sig, 8) == 0);
    std::vector<uint8_t> idat;
    int chunks = 0;
    bool crc_ok = true, end = false;
    for (size_t at = 8; at + 12 <= f.size() && !end;) {
      const uint32_t n = be32(&f[at]);
      if (at + 12 + n > f.size()) break;
      crc_ok = crc_ok && png_store::crc32(0, &f[at + 4], 4 + n) == be32(&f[at + 8 + n]);
      if (memcmp(&f[at + 4], "IHDR", 4) == 0) {
        EXPECT(n == 13 && be32(&f[at + 8]) == w && be32(&f[at + 12]) == h && f[at + 16] == 8 &&
               f[at + 17] == 2);
      } else if (memcmp(&f[at + 4], "IDAT", 4) == 0) {
        idat.assign(&f[at + 8], &f[at + 8] + n);
      } else if (memcmp(&f[at + 4], "IEND", 4) == 0) {
        end = n == 0 && at + 12 == f.size();
      }
      ++chunks, at += 12 + n;
    }
    EXPECT(chunks == 3 && crc_ok && end);
    EXPECT(idat.size() > 6 && (idat[0] * 256 + idat[1]) % 31 == 0 && (idat[0] & 15) == 8);
    std::vector<uint8_t> raw;
    size_t at = 2;
    bool last = false;
    while (!last && at + 5 <= idat.size()) {
      last = (idat[at] & 1) != 0;
      EXPECT((idat[at] >> 1) == 0);  // stored
      const uint32_t n = idat[at + 1] | uint32_t(idat[at + 2]) << 8;
      EXPECT((n ^ (idat[at + 3] | uint32_t(idat[at + 4]) << 8)) == 0xFFFF);
      if (at + 5 + n > idat.size()) break;
      raw.insert(raw.end(), &idat[at + 5], &idat[at + 5] + n);
      at += 5 + n;
    }
    EXPECT(last && raw.size() == size_t(h) * (1 + w * 3) && at + 4 == idat.size());
    if (last && at + 4 == idat.size())
      EXPECT(be32(&idat[at]) == png_store::adler32(1, raw.data(), raw.size()));
    bool same = raw.size() == size_t(h) * (1 + w * 3);
    for (uint32_t y = 0; same && y < h; ++y)
      same = raw[y * (1 + w * 3)] == 0 &&
             memcmp(&raw[y * (1 + w * 3) + 1], &rgb[y * w * 3], w * 3) == 0;
    EXPECT(same);
  }
  if (failures != 0) return 1;
  printf("PASS menu\n");
  return 0;
}
