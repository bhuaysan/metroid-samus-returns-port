// Three guards of the write-back rule that tests/pica/g_targets.cpp does not pin, on register
// values and VRAM bytes we wrote.
//   (1) a draw that writes only the stencil still makes the depth buffer changed, so a flush
//       writes it back (and leaves the colour buffer alone);
//   (2) a flush writes back only what changed: a buffer whose bytes in VRAM were changed under
//       the held copy (a MEMORY record) is not overwritten by a flush after a draw that wrote
//       the other buffer only, in both directions;
//   (3) a buffer changed by a draw that wrote depth or stencil only, and then moved by the
//       registers, stops at the register that names the other buffer, in bind and in flush.
// A flush writes nothing to VRAM: the flushed bytes reach it at the first reader or at the end
// (Targets::finish), which writes back only what changed.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 16, kH = 16, kColour = 0x18001000, kDepth = 0x18003000;
constexpr uint32_t kSentinel = 0xDEADBEEF;

uint8_t* at(uint32_t pa, uint32_t x, uint32_t y) {
  return vram + (pa - pica::kVramPhysical) + 4 * size_t(pica::tiled_index(x, y, kW));
}

uint32_t word(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

void set_word(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A 16x16 RGBA8 colour buffer and a D24S8 depth buffer; `colour_write` is COLORBUFFER_WRITE
// (0xF or 0), `depth_bits` DEPTHBUFFER_WRITE (bit 0 stencil, bit 1 depth).
void setup(pica::Gpu& g, uint32_t colour_write, uint32_t depth_bits) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},          {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF},          {0x113, colour_write},
                              {0x114, 3},           {0x115, depth_bits}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

// Colour pixel n = y * 16 + x is the VRAM bytes A 0x80, B n ^ 0x5A, G 255 - n, R n; depth n *
// 0x10101 in bits 0-23 and stencil n in bits 24-31.
void fill() {
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t n = uint8_t(y * kW + x), c[4] = {0x80, uint8_t(n ^ 0x5A), uint8_t(255 - n), n};
      memcpy(at(kColour, x, y), c, 4);
      set_word(at(kDepth, x, y), uint32_t(n) << 24 | ((n * 0x10101u) & 0xFFFFFF));
    }
}

constexpr uint32_t kDepth00 = 0x00000000;

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // (1) A stencil-only draw (DEPTHBUFFER_WRITE bit 0, no colour write): the flush writes the
  // depth buffer back, with the stencil the draw cleared and the depth it loaded, and leaves
  // the colour buffer's bytes alone.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0, 1);
    fill();
    CHECK(t.bind(g) == pica::kNumRegs);
    glClearStencil(0x7E);
    glClear(GL_STENCIL_BUFFER_BIT);
    set_word(at(kColour, 0, 0), kSentinel);
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(word(at(kDepth, 0, 0)) == kDepth00);  // lazy: nothing written at the flush
    CHECK(t.finish());
    CHECK(word(at(kDepth, 0, 0)) == (0x7Eu << 24 | kDepth00));
    CHECK(word(at(kDepth, 5, 3)) == (0x7Eu << 24 | ((0x35u * 0x10101u) & 0xFFFFFF)));
    CHECK(word(at(kColour, 0, 0)) == kSentinel);
    CHECK(word(at(kColour, 5, 3)) == (0x35u << 24 | (255 - 0x35u) << 16 | (0x35u ^ 0x5Au) << 8 | 0x80u));
  }

  // (2a) A depth-only draw: the colour buffer's bytes in VRAM, changed after the load, are not
  // written over.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0, 2);
    fill();
    CHECK(t.bind(g) == pica::kNumRegs);
    glClearDepthf(1.0f);
    glClear(GL_DEPTH_BUFFER_BIT);
    set_word(at(kColour, 0, 0), kSentinel);
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(t.finish());
    CHECK(word(at(kDepth, 0, 0)) == 0x00FFFFFFu);      // depth written, the stencil (0) kept
    CHECK(word(at(kColour, 0, 0)) == kSentinel);
    CHECK(word(at(kColour, 1, 0)) == 0x01FE5B80u);      // another pixel: as loaded
  }

  // (2b) A colour-only draw: the depth buffer's bytes in VRAM are not written over.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0xF, 0);
    fill();
    CHECK(t.bind(g) == pica::kNumRegs);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    set_word(at(kDepth, 0, 0), kSentinel);
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(t.finish());
    CHECK(word(at(kColour, 0, 0)) == 0x0000FFFFu);      // the bytes A, B, G, R of opaque blue
    CHECK(word(at(kDepth, 0, 0)) == kSentinel);
  }

  // (3) A changed buffer that the registers move away from stops, naming the register, when
  // only the depth, or only the stencil, was written (here a draw that wrote no colour).
  for (uint32_t bits = 1; bits <= 2; ++bits) {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0, bits);
    fill();
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x11D, (kColour + 0x2000) >> 3);              // the colour buffer moves
    CHECK(t.bind(g) == 0x11D);
    put(g, 0x111, 1);
    CHECK(line_is(g.status(), "pica: STOP COLORBUFFER_LOC (0x11D) frame 0"));

    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    setup(h, 0, bits);
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x11C, (kDepth + 0x2000) >> 3);               // the depth buffer moves
    CHECK(u.bind(h) == 0x11C);
    put(h, 0x111, 1);
    CHECK(line_is(h.status(), "pica: STOP DEPTHBUFFER_LOC (0x11C) frame 0"));
  }
  return pass("guards");
}
