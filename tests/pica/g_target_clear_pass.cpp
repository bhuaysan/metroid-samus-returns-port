// Clears that are part of the pass of the draws that follow (runtime/pica/replay/targets.cpp,
// #277): profile::gl_own_clears counts those in a pass of their own. A pair over VRAM that repeats
// one word in colour and in depth is bound for the first time: both loads are cleared in the
// pair's framebuffer object. Once followed by a draw, once by none; 16x16 at 1x.
// A fill of a held buffer is not cleared until the buffer is used (Surface::due): then in the
// pair's pass, never when it is filled again first, and with no draw memory keeps the fill. A
// taller pair over a filled or drawn 16x8 one takes two values, the second inside a scissor. A
// buffer given a filled one's content (mirror()) reaches memory with it.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 16, kH = 16, kBytes = kW * kH * 4;
constexpr uint32_t kColour = 0x18200000, kDepth = 0x18210000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g, uint32_t colour, uint32_t depth, uint32_t h = kH) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},   {0x11B, 0},     {0x11E, dim},
                              {0x06E, dim},        {0x11D, colour >> 3},           {0x11C, depth >> 3},
                              {0x112, 0xF},        {0x113, 0xF},   {0x114, 3},     {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

void fill_vram(uint32_t pa, uint32_t word) {
  for (uint32_t i = 0; i < kBytes; i += 4) memcpy(vram + (pa - pica::kVramPhysical) + i, &word, 4);
}

uint32_t word(uint32_t pa, uint32_t i) {
  uint32_t v;
  memcpy(&v, vram + (pa - pica::kVramPhysical) + 4 * i, 4);
  return v;
}

// Every GL pixel of the bound colour buffer is `rgba`, but the first `painted` rows are `top`.
bool colour_is(uint32_t rgba, uint32_t painted = 0, uint32_t top = 0) {
  static uint32_t got[kW * kH];
  glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, got);
  for (uint32_t i = 0; i < kW * kH; ++i)
    if (got[i] != (i < painted * kW ? top : rgba)) return false;
  return true;
}

bool depth_is(uint32_t gl_word) {
  static uint32_t got[kW * kH];
  glReadPixels(0, 0, kW, kH, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
  for (uint32_t i = 0; i < kW * kH; ++i)
    if (got[i] != gl_word) return false;
  return true;
}

// A draw into the first `rows` rows of the bound colour buffer: a clear inside a scissor.
void paint(uint32_t rgba, uint32_t rows) {
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, kW, GLsizei(rows));
  glClearColor((rgba & 0xFF) / 255.0f, (rgba >> 8 & 0xFF) / 255.0f, (rgba >> 16 & 0xFF) / 255.0f,
               (rgba >> 24) / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
}

// A MemoryFill of `bytes` at `pa`, as the replay does it: told first, then in memory.
void memory_fill(targets::Targets& t, uint32_t pa, uint32_t word, uint32_t bytes = kBytes) {
  static uint8_t data[kBytes];
  for (uint32_t i = 0; i < bytes; i += 4) memcpy(data + i, &word, 4);
  CHECK(t.sync(pa, bytes, true, data));
  memcpy(vram + (pa - pica::kVramPhysical), data, bytes);
}

void fills() {
  for (int draws = 0; draws < 2; ++draws) {
    profile::reset();
    profile::on = true;
    fill_vram(kColour, 0x11223344u);
    fill_vram(kDepth, 0x5AFFFFFFu);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth);
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x111, 1);
    memory_fill(t, kColour, 0x01020304u);
    memory_fill(t, kColour, 0x55667788u);  // the first is never cleared
    memory_fill(t, kDepth, 0x07000000u);
    CHECK(profile::gl_fills == 3 && profile::gl_own_clears == 0);
    if (draws != 0) {
      CHECK(t.bind(g) == pica::kNumRegs);
      paint(0xAABBCCDDu, 4);
      CHECK(colour_is(0x88776655u, 4, 0xAABBCCDDu));
      CHECK(depth_is(0x00000007u));
      put(g, 0x111, 1);
    }
    CHECK(t.finish());
    CHECK(profile::gl_own_clears == 0);
    uint32_t painted = 0, filled = 0;
    for (uint32_t i = 0; i < kW * kH; ++i)
      painted += word(kColour, i) == 0xDDCCBBAAu, filled += word(kColour, i) == 0x55667788u;
    CHECK(painted == (draws != 0 ? 4 * kW : 0) && painted + filled == kW * kH);
    CHECK(word(kDepth, 0) == 0x07000000u && word(kDepth, kW * kH - 1) == 0x07000000u);
  }
}

// A 16x8 pair, then a 16x16 one at the same addresses: memory rows 0-7 are the small buffers',
// rows 8-15 hold another word. `drawn`: the small colour and depth are uploads, not a fill's.
void resized(bool drawn) {
  profile::reset();
  profile::on = true;
  for (uint32_t i = 0; i < kBytes; i += 4) {
    const uint32_t c = i < kBytes / 2 ? 0x11223344u : 0x55667788u;
    const uint32_t d = i < kBytes / 2 ? 0x01000000u : 0x02FFFFFFu;
    memcpy(vram + (kColour - pica::kVramPhysical) + i, &c, 4);
    memcpy(vram + (kDepth - pica::kVramPhysical) + i, &d, 4);
  }
  if (drawn)  // one pixel of another word: the small pair is uploaded
    vram[kColour - pica::kVramPhysical] ^= 1, vram[kDepth - pica::kVramPhysical + 3] ^= 1;
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g, kColour, kDepth, kH / 2);
  CHECK(t.bind(g) == pica::kNumRegs);
  put(g, 0x111, 1);
  if (!drawn) {
    memory_fill(t, kColour, 0x11223344u, kBytes / 2);
    memory_fill(t, kDepth, 0x01000000u, kBytes / 2);
  }
  setup(g, kColour, kDepth);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(profile::gl_own_clears == 0);
  static uint32_t got[kW * kH];
  for (int b = 0; b < 2; ++b) {
    if (b == 0)
      glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, got);
    else
      glReadPixels(0, 0, kW, kH, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
    // GL's rows from its first: memory rows 15-8, then 7-0. A pixel of the last GL rows.
    CHECK(got[0] == (b == 0 ? 0x88776655u : 0xFFFFFF02u));
    CHECK(got[kW * kH / 2 - 1] == (b == 0 ? 0x88776655u : 0xFFFFFF02u));
    CHECK(got[kW * kH / 2 + 17] == (b == 0 ? 0x44332211u : 0x00000001u));
  }
  CHECK(glGetError() == GL_NO_ERROR);
  put(g, 0x111, 1);
  CHECK(t.finish());
}

// A second pair's buffers given the content of the first's, which are due a fill's clear.
void mirrored() {
  constexpr uint32_t kSecond = 0x18220000;
  for (int swap = 0; swap < 2; ++swap) {
    fill_vram(kColour, 0x11223344u);
    fill_vram(kDepth, 0x5AFFFFFFu);
    fill_vram(kSecond, 0x99999999u);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth);
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x111, 1);
    memory_fill(t, kColour, 0x55667788u);
    bool by_memory = true;
    CHECK(t.mirror(false, kColour, kSecond, kW, kH, swap != 0, &by_memory) && !by_memory);
    CHECK(t.finish());
    CHECK(word(kSecond, 0) == 0x55667788u && word(kSecond, kW * kH - 1) == 0x55667788u);
  }
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  for (int draws = 0; draws < 2; ++draws) {
    profile::reset();
    profile::on = true;
    fill_vram(kColour, 0x11223344u);
    fill_vram(kDepth, 0x5AFFFFFFu);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(profile::tally(profile::kClearedLoads) == 2 && profile::gl_own_clears == 0);
    if (draws != 0) paint(0x88776655u, 4);
    CHECK(colour_is(0x44332211u, draws != 0 ? 4 : 0, 0x88776655u));
    CHECK(depth_is(0xFFFFFF5Au));
    put(g, 0x111, 1);
    CHECK(t.finish());
    CHECK(glGetError() == GL_NO_ERROR);
    // The bytes written back: what was painted, the load's word elsewhere, depth as it was.
    CHECK(word(kDepth, 0) == 0x5AFFFFFFu && word(kDepth, kW * kH - 1) == 0x5AFFFFFFu);
    uint32_t painted = 0;
    for (uint32_t i = 0; i < kW * kH; ++i) painted += word(kColour, i) == 0x55667788u;
    CHECK(painted == (draws != 0 ? 4 * kW : 0));
  }
  fills();
  resized(false);
  resized(true);
  mirrored();
  glFinish();
  return pass("target_clear_pass");
}
