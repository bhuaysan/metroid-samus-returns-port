// A buffer bound at another height in the place of a held one (runtime/pica/replay/targets.cpp,
// Targets::bind): the memory rows both have come from the held buffer in GL, only the others
// from VRAM. Memory row r is GL row h - 1 - r. A 16x16 pair and a 16x8 pair at the same colour
// and depth addresses (16x8 is the first 8 memory rows of 16x16); then the same at a scale
// (native_screens and twice_screens: 240x400 and 240x320, both at 2/1). The counts and pixels
// below are worked out by hand.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kColour = 0x18300000, kDepth = 0x18310000;
// The scaled pair's depth: 240x400 is 384000 bytes, so it lies 1 MiB from the colour buffer.
constexpr uint32_t kFarDepth = 0x18400000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g, uint32_t w, uint32_t h, uint32_t depth = kDepth) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, depth >> 3},  {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

// The VRAM word of pixel (x, r) (memory row r) of a buffer `w` wide at physical `pa`.
uint8_t* at(uint32_t pa, uint32_t x, uint32_t r, uint32_t w) {
  return vram + (pa - pica::kVramPhysical) + 4 * size_t(pica::tiled_index(x, r, w));
}

// Colour of memory pixel (x, r): R x, G r, B 0x5A, A 0x80 (VRAM bytes A, B, G, R); depth
// (r * 16 + x) * 0x10101 with stencil r.
void fill(uint32_t w, uint32_t h) {
  for (uint32_t r = 0; r < h; ++r)
    for (uint32_t x = 0; x < w; ++x) {
      const uint8_t c[4] = {0x80, 0x5A, uint8_t(r), uint8_t(x)};
      memcpy(at(kColour, x, r, w), c, 4);
      const uint32_t d = r << 24 | (((r * 16 + x) * 0x10101u) & 0xFFFFFF);
      memcpy(at(kDepth, x, r, w), &d, 4);
    }
}
uint32_t gl_colour(uint32_t x, uint32_t r) { return 0x805A0000u | r << 8 | x; }
uint32_t gl_depth(uint32_t x, uint32_t r) { return (((r * 16 + x) * 0x10101u) & 0xFFFFFF) << 8 | r; }

uint64_t loads() {
  uint64_t n = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) n += profile::loads[i].count;
  return n;
}
uint64_t bytes() {
  uint64_t n = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i)
    n += profile::loads[i].colour_bytes + profile::loads[i].depth_bytes;
  return n;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  profile::reset();
  profile::on = true;
  static uint32_t got[480 * 800];

  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    fill(16, 16);
    setup(g, 16, 16);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(loads() == 2 && bytes() == 2048);
    // A draw over memory rows 0-3 (GL rows 12-15), x 0-7: colour 0x10203040 (R 0x10).
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 12, 8, 4);
    glClearColor(0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    put(g, 0x111, 1);

    // 16x8: its 8 rows are memory rows 0-7, GL rows 8-15 of the 16x16: copied, nothing loaded.
    setup(g, 16, 8);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(loads() == 2 && profile::gl_resizes == 2);
    CHECK(profile::overlaps[profile::kOverlapResized] == 1);
    glReadPixels(0, 0, 16, 8, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t y = 0; y < 8; ++y)
      for (uint32_t x = 0; x < 16; ++x) {
        const uint32_t r = 7 - y;
        CHECK(got[y * 16 + x] == (r < 4 && x < 8 ? 0x40302010u : gl_colour(x, r)));
      }
    glReadPixels(0, 0, 16, 8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
    for (uint32_t y = 0; y < 8; ++y)
      for (uint32_t x = 0; x < 16; ++x) CHECK(got[y * 16 + x] == gl_depth(x, 7 - y));

    // A draw into all of the 16x8 colour, then back to 16x16: memory rows 0-7 (GL rows 8-15)
    // copied from the 16x8, rows 8-15 (GL rows 0-7) loaded: 512 bytes each way.
    glClearColor(0x01 / 255.0f, 0x02 / 255.0f, 0x03 / 255.0f, 0x04 / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    put(g, 0x111, 1);
    setup(g, 16, 16);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(loads() == 4 && bytes() == 2048 + 1024 && profile::gl_resizes == 4);
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t y = 0; y < 16; ++y)
      for (uint32_t x = 0; x < 16; ++x) {
        const uint32_t r = 15 - y;
        CHECK(got[y * 16 + x] == (r < 8 ? 0x04030201u : gl_colour(x, r)));
      }
    glReadPixels(0, 0, 16, 16, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
    for (uint32_t y = 0; y < 16; ++y)
      for (uint32_t x = 0; x < 16; ++x) CHECK(got[y * 16 + x] == gl_depth(x, 15 - y));
    // The 16x8's draw reached VRAM when it was dropped; the end writes the same back.
    CHECK(t.finish());
    uint32_t v;
    memcpy(&v, at(kColour, 3, 2, 16), 4);
    CHECK(v == 0x01020304u);
    memcpy(&v, at(kColour, 3, 12, 16), 4);
    CHECK(v == 0x030C5A80u);

    // A fill over all 16x16 colour bytes while the 16x8 is held clears the 16x8 in GL; the next
    // 16x16 takes its 8 rows from it and loads the other 8 (the fill's bytes in VRAM).
    put(g, 0x111, 1);
    setup(g, 16, 8);
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x111, 1);
    const uint64_t before = loads();
    static uint8_t ones[1024];
    for (uint32_t i = 0; i < sizeof ones; i += 4) {
      const uint32_t f = 0x11223344u;
      memcpy(ones + i, &f, 4);
    }
    const uint64_t fills = profile::gl_fills;
    CHECK(t.sync(kColour, sizeof ones, true, ones));
    memcpy(vram + (kColour - pica::kVramPhysical), ones, sizeof ones);
    CHECK(profile::gl_fills == fills + 1);
    setup(g, 16, 16);
    CHECK(t.bind(g) == pica::kNumRegs);
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t i = 0; i < 256; ++i) CHECK(got[i] == 0x44332211u);
    CHECK(loads() == before + 2);  // GL rows 0-7 of colour and depth from VRAM
    put(g, 0x111, 1);
    CHECK(t.finish());
  }

  // Buffers of one value since a fill: a bind at another height clears them to it, no copy. A
  // buffer drawn into after the fill is copied again.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    fill(16, 16);
    setup(g, 16, 16);
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x111, 1);
    static uint8_t red[1024], far[1024];
    for (uint32_t i = 0; i < sizeof red; i += 4) {
      const uint32_t c = 0x11223344u, d = 0x00FFFFFFu;
      memcpy(red + i, &c, 4);
      memcpy(far + i, &d, 4);
    }
    CHECK(t.sync(kColour, sizeof red, true, red));
    memcpy(vram + (kColour - pica::kVramPhysical), red, sizeof red);
    CHECK(t.sync(kDepth, sizeof far, true, far));
    memcpy(vram + (kDepth - pica::kVramPhysical), far, sizeof far);

    const uint64_t copies = profile::tally(profile::kGlCopies), before = loads();
    setup(g, 16, 8);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(profile::tally(profile::kGlCopies) == copies && loads() == before);
    glReadPixels(0, 0, 16, 8, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t i = 0; i < 128; ++i) CHECK(got[i] == 0x44332211u);
    glReadPixels(0, 0, 16, 8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
    for (uint32_t i = 0; i < 128; ++i) CHECK(got[i] == 0xFFFFFF00u);

    glClearColor(0x01 / 255.0f, 0x02 / 255.0f, 0x03 / 255.0f, 0x04 / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    put(g, 0x111, 1);
    // Depth is filled again, colour is not. The depth rows from VRAM repeat the fill's word:
    // cleared, with the 16x8's value.
    CHECK(t.sync(kDepth, 512, true, far));
    memcpy(vram + (kDepth - pica::kVramPhysical), far, 512);
    setup(g, 16, 16);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(profile::tally(profile::kGlCopies) == copies + 1);
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t y = 0; y < 16; ++y)
      for (uint32_t x = 0; x < 16; ++x)
        CHECK(got[y * 16 + x] == (y >= 8 ? 0x04030201u : 0x44332211u));
    glReadPixels(0, 0, 16, 16, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
    for (uint32_t i = 0; i < 256; ++i) CHECK(got[i] == 0xFFFFFF00u);
    put(g, 0x111, 1);
    CHECK(t.finish());
  }

  // At a scale: 240x400 then 240x320, both at 2/1 (480x800, 480x640 in GL). A draw over memory
  // rows 0-9 (GL rows 780-799 of the 480x800) reaches GL rows 620-639 of the 480x640.
  {
    targets::native_screens = targets::twice_screens = true;
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    memset(vram + (kColour - pica::kVramPhysical), 0, 240 * 400 * 4);
    setup(g, 240, 400, kFarDepth);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(t.bound_gl_width() == 480 && t.bound_gl_height() == 800);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 780, 480, 20);
    glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    put(g, 0x111, 1);
    const uint64_t before = loads(), resizes = profile::gl_resizes;
    setup(g, 240, 320, kFarDepth);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(t.bound_gl_height() == 640);
    CHECK(loads() == before && profile::gl_resizes == resizes + 2);
    glReadPixels(0, 618, 480, 22, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t y = 0; y < 22; ++y)
      for (uint32_t x = 0; x < 480; ++x) CHECK(got[y * 480 + x] == (y < 2 ? 0u : 0xFFFF00FFu));
    put(g, 0x111, 1);
    CHECK(t.finish());
    targets::native_screens = targets::twice_screens = false;
  }
  glFinish();
  return pass("target_resize");
}
