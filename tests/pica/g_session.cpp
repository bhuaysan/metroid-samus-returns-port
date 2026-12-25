// The replay session's count of screen changes (runtime/pica/replay/replay.h
// session_screen_changes), which a caller can read to leave out a present of the picture already
// shown. Capture frame records we wrote, replayed through session_frame() in a headless GLES 3.2
// context: a frame with only its last FBINFO changes nothing; a DisplayTransfer and the FBINFO it
// causes is one change; a MEMORY record into a loaded screen's framebuffer is one, up to its last
// byte; a MEMORY record beside it, or before any screen is loaded, is none. Per screen
// (session_screen_changes_of): a screen counts its first load, a load from another framebuffer,
// and a DisplayTransfer or MEMORY record into the framebuffer it shows - never the other screen's.
// The last block: a frame whose last draw is held as a repeat (pipeline.h) is drawn at the frame's
// end (replay.cpp one_frame), not when the next frame reads the buffer: the colour buffer in GL
// after the frame equals that of the same draws made one by one.
#include <GLES3/gl32.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "../../runtime/shared/fill_record.h"
#include "egl.h"
#include "pica_test.h"
#include "pipeline.h"
#include "replay.h"
#include "session_test.h"

namespace {

using namespace st;

// A live fill must work both with and without a planner. The following
// nonuniform MEMORY catches a planner entry shifted by one record.
void compact_fill(bool plan) {
  constexpr uint32_t colour = 0x11223344;
  Frame f;
  f.gx({2, kVram, colour, kVram + kTopBytes, 0, 0, 0, 0x201});
  f.head(fill_record::kType, fill_record::kBytes);
  f.word(kVram);
  f.word(kTopBytes);
  f.word(colour);
  const uint32_t patch[] = {7, 9};
  f.memory_bytes(kVram + 8, patch, sizeof patch);
  if (plan) {
    List l;
    l.put(0x010, 0x12345678);
    f.list(kLinear, l.w);
  }
  f.gx({3, kBottomIn, kBottomOut, 320 << 16 | 240, 320 << 16 | 240, 0x1000});
  f.fbinfo(true, kVram);
  f.fbinfo(true, kVram);
  Session* s = session_open();
  CHECK(s != nullptr);
  const auto r = f.record(0);
  CHECK(session_frame(s, r.data(), uint32_t(r.size()), 0, nullptr) == 0);
  uint32_t rows;
  const uint8_t* top = session_screen(s, 0, &rows);
  CHECK(top != nullptr && rows == 400);
  for (uint32_t i = 0; i < kTopBytes; i += 4) {
    uint32_t word;
    memcpy(&word, top + i, 4);
    CHECK(word == (i == 8 ? patch[0] : i == 12 ? patch[1] : colour));
  }
  session_close(s);
}

void reject_fill(uint32_t addr, uint32_t size, uint32_t value, const char* reason) {
  Frame f;
  f.gx({2, kVram, 1, kVram + 8, 0, 0, 0, 0x201});
  f.head(fill_record::kType, fill_record::kBytes);
  f.word(addr);
  f.word(size);
  f.word(value);
  f.fbinfo(false);
  Session* s = session_open();
  CHECK(s != nullptr);
  const auto r = f.record(0);
  CHECK(session_frame(s, r.data(), uint32_t(r.size()), 0, nullptr) == 2);
  CHECK(strstr(session_line(s), reason) != nullptr);
  session_close(s);
}

// One frame of `n` draws of the quad, draw i moved by c20 = (24 i / 240, 0); BLEND_COLOR (0x103,
// unused by the blend One, Zero) is `blend(i)` for draw i, so a draw is a repeat of the one before
// it when it has the same value. The colour buffer's pixels in GL after the frame in `px`
// (kDrawW * kDrawH RGBA); false if the frame failed.
template <class F>
bool draw_frame(uint32_t n, F blend, std::vector<uint8_t>* px) {
  Session* s = session_open();
  CHECK(s != nullptr);
  static const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
  float vertex[4][8];
  const float xs[4] = {-1.0f + 4.25f / 120, -1.0f + 12.25f / 120, -1.0f + 12.25f / 120,
                       -1.0f + 4.25f / 120},
              ys[4] = {-1.0f + 4.25f / 160, -1.0f + 4.25f / 160, -1.0f + 12.25f / 160,
                       -1.0f + 12.25f / 160};
  for (uint32_t k = 0; k < 4; ++k) {
    const float vx[8] = {xs[k], ys[k], -0.5f, 1, 1, 0, 0, 1};
    memcpy(vertex[k], vx, sizeof vx);
  }
  Frame f;
  f.memory_bytes(kVram + 0x10100, index, sizeof index);
  f.memory_bytes(kVram + 0x10200, vertex, sizeof vertex);
  List l;
  l.w = draw_setup();
  for (uint32_t i = 0; i < n; ++i) {
    l.put(0x103, blend(i));
    l.uniform(20, float(i) * 24.0f / kDrawW, 0);
    l.draw();
  }
  l.put(0x010, 0x12345678);  // FINALIZE ends the list
  f.list(kLinear + 0x1000, l.w);
  f.fbinfo(false);
  const std::vector<uint8_t> r = f.record(0);
  const int rc = session_frame(s, r.data(), uint32_t(r.size()), 0, nullptr);
  if (rc != 0) printf("draw frame: %s\n", session_line(s));
  px->assign(size_t(kDrawW) * kDrawH * 4, 0);
  glReadPixels(0, 0, kDrawW, kDrawH, GL_RGBA, GL_UNSIGNED_BYTE, px->data());
  const bool ok = rc == 0 && glGetError() == GL_NO_ERROR;
  session_close(s);
  return ok;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  compact_fill(false);
  compact_fill(true);
  reject_fill(kLinear, 8, 1, "invalid FILL range");
  reject_fill(kVram, 0xFFFFFFF8, 1, "invalid FILL range");
  reject_fill(kVram, 4, 1, "invalid FILL range");
  reject_fill(kVram, 8, 2, "FILL does not match GX MemoryFill");
  Session* s = session_open();
  CHECK(s != nullptr);
  uint32_t k = 0;
  auto play = [&](const Frame& f) {
    const std::vector<uint8_t> r = f.record(k);
    const int rc = session_frame(s, r.data(), uint32_t(r.size()), k, nullptr);
    if (rc != 0) printf("frame %u: %s\n", k, session_line(s));
    ++k;
    return rc;
  };
  // Per screen: (top, bottom) both as expected.
  auto of = [&](uint32_t top, uint32_t bottom) {
    const bool ok = session_screen_changes_of(s, 0) == top && session_screen_changes_of(s, 1) == bottom;
    if (!ok)
      printf("frame %u: per screen %u, %u, expected %u, %u\n", k - 1, session_screen_changes_of(s, 0),
             session_screen_changes_of(s, 1), top, bottom);
    return ok;
  };
  CHECK(session_screen_changes(s) == 0);
  {  // frame 0: a MEMORY record where the bottom screen will be, before any screen is loaded
    Frame f;
    f.memory(kBottomOut, 16);
    f.fbinfo(false);
    CHECK(play(f) == 0 && session_screen_changes(s) == 0 && of(0, 0));
  }
  {  // frame 1: the bottom screen's DisplayTransfer (the plain kind) and its FBINFO
    Frame f;
    f.gx({0x01000103, kBottomIn, kBottomOut, 320 << 16 | 240, 320 << 16 | 240, 0x1000});
    f.fbinfo(true);
    f.fbinfo(true);
    CHECK(play(f) == 0 && session_screen_changes(s) == 1 && of(1, 1));  // both loaded first
    CHECK(session_screen_loaded(s, 0) && session_screen_loaded(s, 1));
  }
  {  // frame 2: only the frame's last FBINFO
    Frame f;
    f.fbinfo(true);
    CHECK(play(f) == 0 && session_screen_changes(s) == 1 && of(1, 1));
  }
  {  // frame 3: MEMORY records just before the bottom screen and just after the top screen
    Frame f;
    f.memory(kBottomOut - 16, 16);
    f.memory(kTopOut + kTopBytes, 16);
    f.fbinfo(true);
    CHECK(play(f) == 0 && session_screen_changes(s) == 1 && of(1, 1));
  }
  {  // frame 4: one MEMORY record into the bottom screen's first bytes, one into the top's last
    Frame f;
    f.memory(kBottomOut, 16);
    f.fbinfo(true);
    CHECK(play(f) == 0 && session_screen_changes(s) == 2 && of(1, 2));
    Frame g;
    g.memory(kTopOut + kTopBytes - 4, 4);
    g.memory(kBottomOut + kBottomBytes - 4, 4);
    g.fbinfo(true);
    CHECK(play(g) == 0 && session_screen_changes(s) == 4 && of(2, 3));
  }
  {  // frame 6: two DisplayTransfers in one frame are two changes
    Frame f;
    f.gx({0x01000103, kBottomIn, kBottomOut, 320 << 16 | 240, 320 << 16 | 240, 0x1000});
    f.fbinfo(true);
    f.gx({0x01000103, kBottomIn, kBottomOut, 320 << 16 | 240, 320 << 16 | 240, 0x1000});
    f.fbinfo(true);
    f.fbinfo(true);
    // Into the bottom screen's framebuffer, each; the FBINFOs load both screens where they were.
    CHECK(play(f) == 0 && session_screen_changes(s) == 6 && of(2, 5));
  }
  {  // frame 7: the top screen's DisplayTransfer into its other framebuffer, then shown from there
    Frame f;
    f.gx({0x01000103, kBottomIn, kTopOut2, 400 << 16 | 240, 400 << 16 | 240, 0x1000});
    f.fbinfo(true, kTopOut2);
    f.fbinfo(true, kTopOut2);
    CHECK(play(f) == 0 && session_screen_changes(s) == 7 && of(3, 5));
  }
  {  // frame 8: back to the first framebuffer, nothing written into it: still another picture
    Frame f;
    f.gx({0x01000103, kBottomIn, kTopOut2 + 0x100000, 400 << 16 | 240, 400 << 16 | 240, 0x1000});
    f.fbinfo(true);
    f.fbinfo(true);
    CHECK(play(f) == 0 && session_screen_changes(s) == 8 && of(4, 5));
    // Repeat the transfer elsewhere. The same framebuffer reload now changes neither screen.
    CHECK(play(f) == 0 && session_screen_changes(s) == 9 && of(4, 5));
  }
  session_close(s);
  {  // the draws of a frame: the last of them held at the frame's end, drawn there
    pipeline::levers = 0;
    // Draws 0 and 1 the same BLEND_COLOR (repeats, held), draw 2 another (it draws them, and is
    // held itself): at the end of the frame one draw is held. One by one, BLEND_COLOR changes
    // with every draw, so each is drawn when it comes.
    std::vector<uint8_t> held, one;
    CHECK(draw_frame(3, [](uint32_t i) { return i < 2 ? 0u : 1u; }, &held));
    CHECK(draw_frame(3, [](uint32_t i) { return i & 1; }, &one));
    uint32_t red_held = 0, red_one = 0, differ = 0;
    for (size_t i = 0; i < held.size(); i += 4) {
      red_held += held[i] > 128, red_one += one[i] > 128;
      differ += memcmp(&held[i], &one[i], 4) != 0;
    }
    printf("frame end: %u red pixels (one by one %u), %u differ\n", red_held, red_one, differ);
    CHECK(red_one == 3 * 64 && red_held == red_one && differ == 0);
  }
  return pass("session");
}
