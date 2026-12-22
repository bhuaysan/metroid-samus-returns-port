// Rows loaded into a buffer that repeat one 32-bit word are cleared in GL instead of uploaded
// (runtime/pica/replay/targets.cpp, Targets::bind): the buffer holds what the upload would give.
// A short pair is bound and flushed, then a taller one at the same addresses, whose added memory
// rows VRAM holds as one word each in colour and depth (16x8 then 16x16 at 1x; 240x320 then
// 240x400 at 2/1). Every pixel of the tall pair is compared with VRAM's bytes. A depth other
// than 0 or 0xFFFFFF, or rows with one pixel of another word, are uploaded.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kColour = 0x18300000, kDepth = 0x18400000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g, uint32_t w, uint32_t h) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3},
                              {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint8_t* at(uint32_t pa, uint32_t x, uint32_t r, uint32_t w) {
  return vram + (pa - pica::kVramPhysical) + 4 * size_t(pica::tiled_index(x, r, w));
}

// The VRAM word of memory pixel (x, r): distinct in the first `short_h` rows, `word` after them,
// but for pixel (5, h - 2) with `odd`.
uint32_t vram_word(uint32_t x, uint32_t r, uint32_t short_h, uint32_t h, uint32_t word, bool odd) {
  if (r < short_h) return (r * 16 + x) * 0x01010101u ^ 0x80402010u;
  return odd && x == 5 && r == h - 2 ? word ^ 0x00010000u : word;
}

// `cleared`: how many of the two buffers' loads of the tall pair are to be clears.
void run(bool scaled, uint32_t colour, uint32_t depth, bool odd, uint64_t cleared) {
  targets::native_screens = targets::twice_screens = scaled;
  const uint32_t w = scaled ? 240 : 16, short_h = scaled ? 320 : 8, h = scaled ? 400 : 16;
  const uint32_t k = scaled ? 2 : 1;
  for (uint32_t r = 0; r < h; ++r)
    for (uint32_t x = 0; x < w; ++x) {
      const uint32_t c = vram_word(x, r, short_h, h, colour, odd);
      const uint32_t d = vram_word(x, r, short_h, h, depth, odd);
      memcpy(at(kColour, x, r, w), &c, 4);
      memcpy(at(kDepth, x, r, w), &d, 4);
    }
  profile::reset();
  profile::on = true;
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g, w, short_h);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(profile::tally(profile::kClearedLoads) == 0);  // distinct pixels: uploaded
  put(g, 0x111, 1);
  setup(g, w, h);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(t.bound_gl_width() == k * w && t.bound_gl_height() == k * h);
  CHECK(profile::tally(profile::kClearedLoads) == cleared);
  static uint32_t got[480 * 800];
  for (int b = 0; b < 2; ++b) {
    if (b == 0)
      glReadPixels(0, 0, GLsizei(k * w), GLsizei(k * h), GL_RGBA, GL_UNSIGNED_BYTE, got);
    else
      glReadPixels(0, 0, GLsizei(k * w), GLsizei(k * h), GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8,
                   got);
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < k * h; ++y)
      for (uint32_t x = 0; x < k * w; ++x) {
        const uint32_t v = vram_word(x / k, h - 1 - y / k, short_h, h, b == 0 ? colour : depth, odd);
        // Colour: the bytes reversed; depth: depth in GL's bits 8-31, stencil in 0-7.
        const uint32_t want = b == 0 ? __builtin_bswap32(v) : v << 8 | v >> 24;
        if (got[size_t(y) * k * w + x] != want) ++wrong;
      }
    CHECK(wrong == 0);
  }
  put(g, 0x111, 1);
  CHECK(t.finish());
  targets::native_screens = targets::twice_screens = false;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  for (int scaled = 0; scaled < 2; ++scaled) {
    const bool s = scaled == 1;
    run(s, 0x11223344u, 0x00000000u, false, 2);  // depth 0, stencil 0
    run(s, 0x00000000u, 0x7FFFFFFFu, false, 2);  // depth 0xFFFFFF, stencil 0x7F
    run(s, 0xFFFFFFFFu, 0x2A000000u, false, 2);  // depth 0, stencil 0x2A
    run(s, 0x80C0E001u, 0x55123456u, false, 1);  // a depth between: uploaded
    run(s, 0x11223344u, 0x00000000u, true, 0);   // one pixel of another word: uploaded
  }
  glFinish();
  return pass("target_clear_load");
}
