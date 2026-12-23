// Clears that are part of the pass of the draws that follow (runtime/pica/replay/targets.cpp,
// #277): profile::gl_own_clears counts those in a pass of their own. A pair over VRAM that repeats
// one word in colour and in depth is bound for the first time: both loads are cleared in the
// pair's framebuffer object. Once followed by a draw, once by none; 16x16 at 1x.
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

void setup(pica::Gpu& g, uint32_t colour, uint32_t depth) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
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
  glFinish();
  return pass("target_clear_pass");
}
