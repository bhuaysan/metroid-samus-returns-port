// The colour and depth buffers as GL targets (runtime/pica/replay/targets.h) on register values
// and VRAM bytes we wrote, in a headless GLES 3.2 context: pica::framebuffer() and each register
// it stops at, the load from VRAM's 8x8 tiles, the lazy write-back of what FRAMEBUFFER_FLUSH left
// (at a reader or writer of VRAM, a bind to other buffers, an INVALIDATE after draws, the end),
// and what FLUSH and INVALIDATE leave alone. The tile layout is checked against the saved gbatek
// "Swizzled texture, 1 tile" table, not against pica::tiled_index. Pairs of buffers that share no
// byte are held at once, and the DisplayTransfer in GL is checked against pica::display_transfer().
// The flush copies nothing, so a reader, an INVALIDATE or the end that meets a buffer drawn into
// after a FLUSH stops, naming the case.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[targets::kFcramBytes];
constexpr uint32_t kW = 16, kH = 16, kColour = 0x18001000, kDepth = 0x18003000;
constexpr uint32_t kBytes = kW * kH * 4, kOther = 0x18005000, kOtherDepth = 0x18007000;

// "3DS Video Texture Swizzling", "Swizzled texture, 1 tile" (3DS GPU - gbatek.html): memory
// position i of a tile holds the pixel y * 8 + x given here.
constexpr uint8_t kTile[64] = {
    0x00, 0x01, 0x08, 0x09, 0x02, 0x03, 0x0A, 0x0B, 0x10, 0x11, 0x18, 0x19, 0x12, 0x13, 0x1A, 0x1B,
    0x04, 0x05, 0x0C, 0x0D, 0x06, 0x07, 0x0E, 0x0F, 0x14, 0x15, 0x1C, 0x1D, 0x16, 0x17, 0x1E, 0x1F,
    0x20, 0x21, 0x28, 0x29, 0x22, 0x23, 0x2A, 0x2B, 0x30, 0x31, 0x38, 0x39, 0x32, 0x33, 0x3A, 0x3B,
    0x24, 0x25, 0x2C, 0x2D, 0x26, 0x27, 0x2E, 0x2F, 0x34, 0x35, 0x3C, 0x3D, 0x36, 0x37, 0x3E, 0x3F};

// The VRAM bytes of pixel (x, y) of the buffer at physical `pa`: tiles along x, then rows of tiles.
uint8_t* at(uint32_t pa, uint32_t x, uint32_t y) {
  uint32_t i = 0;
  while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
  return vram + (pa - pica::kVramPhysical) + 4 * (((y / 8) * (kW / 8) + x / 8) * 64 + i);
}

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A w x h RGBA8 colour buffer and a D24S8 depth buffer, both written by draws.
void setup_at(pica::Gpu& g, uint32_t w, uint32_t h, uint32_t colour, uint32_t depth) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},        {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

// The 16x16 pair most checks use.
void setup(pica::Gpu& g) { setup_at(g, kW, kH, kColour, kDepth); }

uint32_t word(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

// A "draw" that changes only the colour buffer: a clear to R, G, B, A (0-255 each).
void paint(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  glClearColor(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
}

// The pattern: pixel n = y * 16 + x is R n, G 255 - n, B n ^ 0x5A, A 0x80 (VRAM bytes A, B, G,
// R), depth n * 0x10101 and stencil n (depth in bits 0-23 of the VRAM word).
void fill() {
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t n = uint8_t(y * kW + x), c[4] = {0x80, uint8_t(n ^ 0x5A), uint8_t(255 - n), n};
      memcpy(at(kColour, x, y), c, 4);
      const uint32_t d = uint32_t(n) << 24 | ((n * 0x10101u) & 0xFFFFFF);
      memcpy(at(kDepth, x, y), &d, 4);
    }
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  printf("GL_RENDERER %s\n", headless::renderer());

  // Decoding, and every register that stops it.
  {
    pica::Gpu g;
    setup(g);
    pica::Framebuffer fb;
    CHECK(pica::framebuffer(g, &fb) == pica::kNumRegs);
    CHECK(fb.colour_addr == kColour && fb.depth_addr == kDepth && fb.width == 16 && fb.height == 16);
    CHECK(fb.colour_write && fb.depth_write && fb.stencil_write);
    const uint32_t bad[][3] = {
        {0x117, 0x3, 0x117},        {0x117, 0x10002, 0x117},          {0x116, 0x2, 0x116},
        {0x11B, 0x1, 0x11B},        {0x11E, 0x0000F010, 0x11E},       {0x11E, 0x0100F00C, 0x11E},
        {0x11E, 0x0100F810, 0x11E}, {0x11E, 0x0300F010, 0x11E},       {0x06E, 0x0100F018, 0x06E},
        {0x11D, 0x20000000 >> 3, 0x11D}, {0x11D, 0x185FFF00 >> 3, 0x11D}, {0x11D, (kColour >> 3) | 1, 0x11D},
        {0x11C, 0x17FFFF00 >> 3, 0x11C}, {0x112, 0x1, 0x112},           {0x113, 0x7, 0x113},
        {0x114, 0x4, 0x114},        {0x115, 0x8, 0x115}};
    for (const auto& b : bad) {
      pica::Gpu h;
      setup(h);
      put(h, b[0], b[1]);
      CHECK(pica::framebuffer(h, &fb) == b[2]);
    }
  }

  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  // FLUSH and INVALIDATE with nothing held and no buffer set act on nothing and do not stop.
  put(g, 0x111, 1);
  put(g, 0x110, 1);
  CHECK(g.status().stop == pica::Stop::kNone);

  // Bind loads both buffers from VRAM, untiled: GL row y (window y) is the buffer's memory row
  // kH - 1 - y, the rows counted from the end as a texture's.
  setup(g);
  fill();
  CHECK(t.bind(g) == pica::kNumRegs);
  static uint32_t got[kW * kH];
  auto gl = [](uint32_t n) { return (kH - 1 - n / kW) * kW + n % kW; };  // memory pixel n in GL
  glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, got);
  for (uint32_t n = 0; n < kW * kH; ++n)
    CHECK(got[gl(n)] == (0x80u << 24 | (n ^ 0x5A) << 16 | (255 - n) << 8 | n));
  glReadPixels(0, 0, kW, kH, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
  CHECK(glGetError() == GL_NO_ERROR);
  for (uint32_t n = 0; n < kW * kH; ++n) CHECK(got[gl(n)] == (((n * 0x10101u) & 0xFFFFFF) << 8 | n));

  // A "draw" (a clear, then one pixel at GL's x 9, y 2: memory row 13) and FLUSH, then a reader
  // of one colour byte: both buffers are written back in tiles at the reader, not at the flush.
  glClearColor(0x33 / 255.0f, 0x66 / 255.0f, 0x99 / 255.0f, 0xCC / 255.0f);
  glClearDepthf(1.0f);
  glClearStencil(0x5A);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);
  glScissor(9, 2, 1, 1);
  glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
  glClearDepthf(0.0f);
  glClearStencil(0x01);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  const uint32_t after = kDepth + kW * kH * 4, sentinel = 0xA5A5A5A5;
  memcpy(vram + (after - pica::kVramPhysical), &sentinel, 4);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
  CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u && word(at(kDepth, 0, 0)) == 0x00000000u);
  CHECK(t.sync(after, 4, false));  // a reader next to the buffers: nothing is written
  CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u && word(at(kDepth, 0, 0)) == 0x00000000u);
  CHECK(t.sync(kColour + kBytes - 1, 1, false));
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const bool one = x == 9 && y == kH - 1 - 2;
      CHECK(word(at(kColour, x, y)) == (one ? 0xFF0000FFu : 0x336699CCu));
      CHECK(word(at(kDepth, x, y)) == (one ? 0x01000000u : 0x5AFFFFFFu));
    }
  CHECK(word(vram + (after - pica::kVramPhysical)) == sentinel);

  // Nothing changed since that flush: a second FLUSH writes nothing. A writer of VRAM in the
  // buffers (here the test's own fill) syncs first; the next bind loads what it wrote.
  CHECK(t.sync(kDepth, kBytes, true));
  fill();
  put(g, 0x111, 1);
  CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u && g.status().stop == pica::Stop::kNone);

  // INVALIDATE drops what was not flushed; the next bind loads VRAM again (memory pixel 0 is GL's
  // top row).
  CHECK(t.bind(g) == pica::kNumRegs);
  glReadPixels(0, kH - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
  CHECK(got[0] == 0x805AFF00u);
  paint(0x10, 0x20, 0x30, 0x40);
  put(g, 0x110, 1);
  put(g, 0x111, 1);
  CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u);
  CHECK(t.bind(g) == pica::kNumRegs);
  glReadPixels(0, kH - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
  CHECK(got[0] == 0x805AFF00u);

  // A draw, FLUSH, INVALIDATE, the next bind. Nothing is written and nothing is loaded: GL keeps
  // what it holds, and VRAM gets it at the end (finish).
  paint(0x11, 0x22, 0x33, 0x44);
  put(g, 0x111, 1);
  put(g, 0x110, 1);
  CHECK(t.bind(g) == pica::kNumRegs);
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
  CHECK(got[0] == 0x44332211u && word(at(kColour, 0, 0)) == 0x00FF5A80u);
  // A bind is a draw's start (it marks the buffers changed), so the end right after it meets a
  // buffer drawn into after a FLUSH and stops, writing nothing there; after the next FLUSH the
  // end writes the buffer.
  CHECK(!t.finish() && t.stop_case() != nullptr && word(at(kColour, 0, 0)) == 0x00FF5A80u);
  put(g, 0x111, 1);
  CHECK(t.finish());
  CHECK(word(at(kColour, 0, 0)) == 0x11223344u && word(at(kColour, 15, 15)) == 0x11223344u);

  // After a FLUSH, more draws (the INVALIDATE is in its own block below, as it stops).
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(0x55, 0x66, 0x77, 0x88);
  put(g, 0x111, 1);
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(0x99, 0xAA, 0xBB, 0xCC);

  // A writer of VRAM over a buffer with draws not flushed cannot go on: false, nothing changes.
  CHECK(!t.sync(kDepth + 8, 4, true));
  CHECK(t.stop_case() == nullptr && t.gl_failure() == nullptr);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);

  // The flush copies nothing, so the flushed bytes live only in the buffer until a draw follows.
  // After a FLUSH and more draws, an INVALIDATE, a reader of VRAM there and the end of a replay
  // each stop, naming the case, instead of seeing the flushed bytes; VRAM is left as it was. A
  // reader elsewhere, and a reader after the next FLUSH, go on.
  for (int c = 0; c < 3; ++c) {
    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    setup(h);
    fill();
    CHECK(u.bind(h) == pica::kNumRegs);
    paint(0x55, 0x66, 0x77, 0x88);
    put(h, 0x111, 1);
    CHECK(u.bind(h) == pica::kNumRegs);
    paint(0x99, 0xAA, 0xBB, 0xCC);
    CHECK(u.sync(kDepth + kBytes, 4, false) && u.stop_case() == nullptr);
    if (c == 0) {
      put(h, 0x110, 1);
      CHECK(line_is(h.status(), "pica: STOP FRAMEBUFFER_INVALIDATE (0x110) frame 0"));
      CHECK(u.stop_case() != nullptr &&
            strcmp(u.stop_case(),
                   "FRAMEBUFFER_INVALIDATE (0x110) after draws that follow a FLUSH") == 0);
    } else if (c == 1) {
      CHECK(!u.sync(kColour + 4, 4, false) && u.gl_failure() == nullptr);
      CHECK(u.stop_case() != nullptr &&
            strcmp(u.stop_case(),
                   "read of 0x18001004+0x4 in render targets drawn into after a FLUSH") == 0);
    } else {
      CHECK(!u.finish() && u.gl_failure() == nullptr);
      CHECK(u.stop_case() != nullptr &&
            strcmp(u.stop_case(), "the end of the replay after draws that follow a FLUSH") == 0);
    }
    CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u && word(at(kColour, 15, 15)) != 0x99AABBCCu);
    if (c == 1) {  // the next FLUSH: the buffer holds the flushed bytes again, the reader goes on
      put(h, 0x111, 1);
      CHECK(u.sync(kColour + 4, 4, false) && u.stop_case() == nullptr);
      CHECK(word(at(kColour, 0, 0)) == 0x99AABBCCu);
    }
  }
  // Only a buffer that owes a flush's bytes and was drawn into since stops: depth drawn into and
  // flushed, then a draw into colour alone; a reader of depth goes on (depth holds the flushed
  // bytes), and an INVALIDATE drops colour's draws, which no flush made owed, as before.
  {
    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    setup(h);
    fill();
    put(h, 0x113, 0);  // colour not written: the draw changes depth and stencil alone
    CHECK(u.bind(h) == pica::kNumRegs);
    glClearDepthf(0.25f);
    glClear(GL_DEPTH_BUFFER_BIT);
    put(h, 0x111, 1);
    put(h, 0x113, 0xF);
    put(h, 0x114, 0);
    put(h, 0x115, 0);
    CHECK(u.bind(h) == pica::kNumRegs);  // colour only
    paint(0x12, 0x34, 0x56, 0x78);
    CHECK(u.sync(kDepth, 4, false) && u.stop_case() == nullptr && u.gl_failure() == nullptr);
    CHECK(word(at(kDepth, 0, 0)) != 0u);  // the flushed depth, written back
    put(h, 0x110, 1);
    CHECK(h.status().stop == pica::Stop::kNone);
    CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u);  // colour's draws dropped, as before
  }

  // Draws that move to a pair that names a held buffer again (here the depth buffer) use it as
  // GL holds it, what a flush left in it written back first; the old colour buffer shares no
  // byte with the new pair and stays held in GL until a reader meets it.
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(0x01, 0x02, 0x03, 0x04);
  put(g, 0x111, 1);
  put(g, 0x110, 1);
  put(g, 0x11D, kOther >> 3);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u);
  CHECK(t.sync(kColour, 4, false));
  CHECK(word(at(kColour, 0, 0)) == 0x01020304u);
  put(g, 0x110, 1);
  put(g, 0x11D, kColour >> 3);

  // With COLORBUFFER_WRITE and DEPTHBUFFER_WRITE off, a bind marks nothing changed.
  put(g, 0x110, 1);
  put(g, 0x113, 0);
  put(g, 0x115, 0);
  CHECK(t.bind(g) == pica::kNumRegs);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  put(g, 0x111, 1);
  CHECK(t.finish());
  CHECK(word(at(kColour, 0, 0)) == 0x01020304u && word(at(kDepth, 0, 0)) == 0x00000000u);

  // A changed buffer that the registers move away from before a flush stops, naming the register.
  put(g, 0x113, 0xF);
  CHECK(t.bind(g) == pica::kNumRegs);
  put(g, 0x11D, (kColour + 0x2000) >> 3);
  CHECK(t.bind(g) == 0x11D);
  put(g, 0x111, 1);
  CHECK(line_is(g.status(), "pica: STOP COLORBUFFER_LOC (0x11D) frame 0"));

  // A writer that meets one buffer (here the depth buffer) while the other owes a
  // flush's bytes writes both back first. A reader of the colour buffer then sees the flushed
  // colour, and a later write there is not overwritten at the end.
  {
    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    setup(h);
    put(h, 0x114, 0);
    put(h, 0x115, 0);
    fill();
    CHECK(u.bind(h) == pica::kNumRegs);
    paint(0x11, 0x22, 0x33, 0x44);
    put(h, 0x111, 1);
    put(h, 0x110, 1);
    CHECK(u.sync(kDepth, 4, true));
    CHECK(u.sync(kColour, 4, false));
    CHECK(word(at(kColour, 0, 0)) == 0x11223344u);
    CHECK(u.sync(kColour, 4, true));
    const uint32_t beef = 0xDEADBEEF;
    memcpy(at(kColour, 0, 0), &beef, 4);
    CHECK(u.finish());
    CHECK(word(at(kColour, 0, 0)) == 0xDEADBEEFu && h.status().stop == pica::Stop::kNone);
  }

  // The depth/stencil read-back's shader pass gives every loaded value back exactly.
  // The pattern's 256 depths n * 0x10101 (0 to 0xFFFFFF) and stencils n are loaded, flushed
  // unchanged and written back: VRAM holds the same words, depth and colour; the GL state the
  // pass uses (program, vertex array, viewport, colour mask, scissor test) is as it was.
  {
    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    setup(h);
    fill();
    static uint8_t before[kBytes];
    memcpy(before, at(kDepth, 0, 0), kBytes);
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x111, 1);
    glViewport(1, 2, 3, 4);
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
    glEnable(GL_SCISSOR_TEST);
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    CHECK(u.sync(kDepth, 4, false));
    CHECK(u.gl_failure() == nullptr);
    for (uint32_t n = 0; n < kW * kH; ++n) {
      if (memcmp(before + 4 * n, at(kDepth, 0, 0) + 4 * n, 4) != 0)
        printf("depth word %u: 0x%08X came back as 0x%08X\n", n, word(before + 4 * n),
               word(at(kDepth, 0, 0) + 4 * n));
      CHECK(memcmp(before + 4 * n, at(kDepth, 0, 0) + 4 * n, 4) == 0);
    }
    GLint vp[4], bound = 0;
    GLboolean mask[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &bound);
    CHECK(vp[0] == 1 && vp[1] == 2 && vp[2] == 3 && vp[3] == 4);
    CHECK(mask[0] && !mask[1] && mask[2] && !mask[3] && glIsEnabled(GL_SCISSOR_TEST));
    CHECK(GLuint(bound) == vao);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(0);
    glDeleteVertexArrays(1, &vao);
    CHECK(glGetError() == GL_NO_ERROR);
    // Every one of the 2^24 depths (each with a stencil byte), in 16 textures of 1024x1024. On
    // llvmpipe one value cannot come back: its sampler gives n x fl(1 / (2^24 - 1)), which is 1.0
    // for both 0xFFFFFE and 0xFFFFFF (the only two depths it does not tell apart), so 0xFFFFFE is
    // read as 0xFFFFFF. That one difference is pinned there. Any other renderer must give every
    // value back.
    const bool soft = strncmp(headless::renderer(), "llvmpipe", 8) == 0;
    for (uint32_t part = 0; part < 16; ++part) {
      const bool exact = u.depth_check(part << 20, 1u << 20, 1);
      if (!exact) printf("%s\n", u.gl_failure());
      if (part < 15 || !soft) CHECK(exact);
      else
        CHECK(!exact && strcmp(u.gl_failure(),
                               "the depth/stencil read-back is not exact on this GPU: 1 of 1048576 "
                               "values came back changed, the first depth 0xFFFFFE stencil 0x01 "
                               "as 0xFFFFFF 0x01") == 0);
    }
  }

  // Pairs of buffers that share no byte stay held when the draws move between them
  // (two screens): the old pair is neither written back at the move nor loaded again
  // when the draws come back; VRAM gets its bytes when something reads them there, or at the end.
  {
    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    setup(h);
    fill();
    memset(vram + (kOther - pica::kVramPhysical), 0, kBytes);
    CHECK(u.bind(h) == pica::kNumRegs);
    paint(0x11, 0x22, 0x33, 0x44);
    put(h, 0x111, 1);
    put(h, 0x11D, kOther >> 3);
    put(h, 0x11C, kOtherDepth >> 3);
    CHECK(u.bind(h) == pica::kNumRegs);
    CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u);  // not written back at the move
    paint(0x55, 0x66, 0x77, 0x88);
    put(h, 0x111, 1);
    put(h, 0x11D, kColour >> 3);
    put(h, 0x11C, kDepth >> 3);
    const uint32_t beef = 0xDEADBEEF;
    memcpy(at(kColour, 1, 0), &beef, 4);  // not a sync()ed write: a load would bring it into GL
    CHECK(u.bind(h) == pica::kNumRegs);
    static uint32_t got[kW * kH];
    glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (uint32_t n = 0; n < kW * kH; ++n) CHECK(got[n] == 0x44332211u);  // not loaded again
    CHECK(word(at(kColour, 0, 0)) == 0x00FF5A80u && word(at(kOther, 0, 0)) == 0u);
    CHECK(u.sync(kOther, 4, false));  // a reader of the other pair: it is written back, alone
    CHECK(word(at(kOther, 0, 0)) == 0x55667788u && word(at(kColour, 0, 0)) == 0x00FF5A80u);
    // The bind back marked the pair changed; the end stops until the next FLUSH.
    CHECK(!u.finish() && u.stop_case() != nullptr && word(at(kColour, 0, 0)) == 0x00FF5A80u);
    put(h, 0x111, 1);
    CHECK(u.finish());
    CHECK(word(at(kColour, 0, 0)) == 0x11223344u && word(at(kColour, 1, 0)) == 0x11223344u);
  }

  // A DisplayTransfer from a held colour buffer whose flushed copy VRAM does not hold
  // yet runs in GL. Its output stays in GL until something reads it (or writes part of it) or the
  // end, and is then pica::display_transfer()'s, byte for byte, for the three transfer kinds
  // (plain, crop, 2x1 downscale), on pseudo-random pixels, into the linear heap and into VRAM.
  {
    const pica::Transfer kinds[3] = {{128, 16, 128, 16, 0x1000},
                                     {128, 16, 64, 16, 0x1004},
                                     {128, 16, 128, 16, 0x01001000}};
    const uint32_t big = 0x18010000, big_depth = 0x18014000, dst[2] = {0x20100000, 0x18020000};
    uint32_t seed = 12345;
    for (int kind = 0; kind < 3; ++kind)
      for (int where = 0; where < 2; ++where) {
        const pica::Transfer& tr = kinds[kind];
        uint32_t in_bytes = 0, out_bytes = 0;
        CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
        pica::Gpu h;
        targets::Targets u(vram, fcram);
        h.set_renderer(&u);
        setup_at(h, 128, 16, big, big_depth);
        uint8_t* in = vram + (big - pica::kVramPhysical);
        for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
        static uint8_t ref[128 * 16 * 3];
        pica::display_transfer(tr, in, ref);
        uint8_t* out = where == 0 ? fcram + (dst[0] - targets::kFcramPhysical)
                                  : vram + (dst[1] - pica::kVramPhysical);
        memset(out, 0xA5, out_bytes);
        bool done = false;
        CHECK(u.transfer(tr, big, in_bytes, dst[where], out_bytes, &done) && !done);  // not flushed
        CHECK(u.bind(h) == pica::kNumRegs);
        CHECK(u.transfer(tr, big, in_bytes, dst[where], out_bytes, &done) && !done);  // nor yet
        put(h, 0x111, 1);
        CHECK(u.transfer(tr, big, in_bytes, dst[where], out_bytes, &done) && done);
        CHECK(out[0] == 0xA5 && out[out_bytes - 1] == 0xA5);  // held in GL
        CHECK(u.sync(dst[where] + out_bytes - 1, 1, false));
        for (uint32_t i = 0; i < out_bytes; ++i)
          if (out[i] != ref[i]) {
            printf("transfer kind %d byte %u: 0x%02X, the CPU's 0x%02X\n", kind, i, out[i], ref[i]);
            CHECK(out[i] == ref[i]);
          }
        // Drawn into after the FLUSH, the buffer no longer holds the flushed bytes;
        // the transfer is the caller's, whose sync() of the source stops by name.
        CHECK(u.bind(h) == pica::kNumRegs);
        CHECK(u.transfer(tr, big, in_bytes, dst[where], out_bytes, &done) && !done);
        CHECK(!u.sync(big, in_bytes, false) && u.stop_case() != nullptr);
      }
  }

  // A tiled RGBA4 to linear RGBA4 transfer whose source is a held colour buffer stops by name:
  // it is not implemented in GL and does not fall back to the CPU silently.
  {
    const uint32_t src = 0x18010000, src_depth = 0x18014000, dst = 0x20100000;
    const pica::Transfer tr = {128, 16, 128, 16, 0x4400};
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    pica::Gpu h;
    targets::Targets u(vram, fcram);
    h.set_renderer(&u);
    setup_at(h, 128, 16, src, src_depth);
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x111, 1);
    bool done = true;
    CHECK(!u.transfer(tr, src, in_bytes, dst, out_bytes, &done) && !done &&
          u.stop_case() != nullptr && strstr(u.stop_case(), "RGBA4") != nullptr);
  }

  // A tiled to tiled RGBA8 to RGBA8 transfer with the 2x2 downscale whose source is a held
  // colour buffer stops by name too: it is not implemented in GL and does not fall back to the
  // CPU silently.
  {
    const uint32_t src = 0x18010000, src_depth = 0x18018000, dst = 0x18030000;
    const pica::Transfer tr = {128, 32, 128, 32, 0x02000020};
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    pica::Gpu h;
    targets::Targets u(vram, fcram);
    h.set_renderer(&u);
    setup_at(h, 128, 32, src, src_depth);
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x111, 1);
    bool done = true;
    CHECK(!u.transfer(tr, src, in_bytes, dst, out_bytes, &done) && !done &&
          u.stop_case() != nullptr && strstr(u.stop_case(), "2x2") != nullptr &&
          strstr(u.stop_case(), "held in GL") != nullptr);
  }

  // The output's life: a writer of part of it gets it in memory first, a writer of
  // all of it drops it; no transfer runs in GL from a colour buffer VRAM already holds, or into a
  // held buffer; screen_texture() gives the output's own texture, or loads memory.
  {
    const pica::Transfer tr = {240, 16, 240, 16, 0x1000};
    const uint32_t src = 0x18010000, src_depth = 0x18014000, dst = 0x20200000;
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    pica::Gpu h;
    targets::Targets u(vram, fcram);
    h.set_renderer(&u);
    setup_at(h, 240, 16, src, src_depth);
    uint8_t* in = vram + (src - pica::kVramPhysical);
    for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t(i * 7 + (i >> 8));
    static uint8_t ref[240 * 16 * 3];
    pica::display_transfer(tr, in, ref);
    uint8_t* out = fcram + (dst - targets::kFcramPhysical);
    memset(out, 0xA5, out_bytes);
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x111, 1);
    bool done = false;
    CHECK(u.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
    // The screen is the output's texture: texel (p, r) holds pixel p of row r as R, G, B.
    const GLuint texture = u.screen_texture(dst, 16, 0);
    CHECK(texture != 0 && out[0] == 0xA5);
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    static uint8_t texels[240 * 16 * 4];
    glReadPixels(0, 0, 240, 16, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    for (uint32_t n = 0; n < 240 * 16; ++n)
      CHECK(texels[4 * n] == ref[3 * n + 2] && texels[4 * n + 1] == ref[3 * n + 1] &&
            texels[4 * n + 2] == ref[3 * n]);
    // A writer of 4 bytes in it: the rest is the output's.
    CHECK(u.sync(dst + 8, 4, true));
    memset(out + 8, 0x5A, 4);
    CHECK(u.finish());
    for (uint32_t i = 0; i < out_bytes; ++i) CHECK(out[i] == (i >= 8 && i < 12 ? 0x5A : ref[i]));
    // Not owed any more: the screen comes from memory, in its own texture, the same texels.
    const GLuint loaded = u.screen_texture(dst, 16, 1);
    CHECK(loaded != 0 && loaded != texture);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, loaded, 0);
    glReadPixels(0, 0, 240, 16, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    for (uint32_t n = 0; n < 240 * 16; ++n)
      CHECK(texels[4 * n] == out[3 * n + 2] && texels[4 * n + 3] == 255);
    // A writer of all of it: the output is dropped, the end writes nothing there.
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x111, 1);
    CHECK(u.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
    CHECK(u.sync(dst, out_bytes, true));
    memset(out, 0x3C, out_bytes);
    CHECK(u.finish());
    CHECK(out[0] == 0x3C && out[out_bytes - 1] == 0x3C);
    // The colour buffer written back (finish): VRAM holds it, the transfer is the caller's.
    CHECK(u.bind(h) == pica::kNumRegs);
    CHECK(u.transfer(tr, src, in_bytes, dst, out_bytes, &done) && !done);
    // Into a held buffer (its own depth buffer): the caller's.
    put(h, 0x111, 1);
    CHECK(u.transfer(tr, src, in_bytes, src_depth, out_bytes, &done) && !done);
    // An output held in GL in VRAM, where draws then bind buffers: it reaches VRAM before the
    // load reads it.
    const uint32_t there = 0x18040000;
    uint8_t* v = vram + (there - pica::kVramPhysical);
    memset(v, 0xA5, out_bytes);
    CHECK(u.transfer(tr, src, in_bytes, there, out_bytes, &done) && done);
    CHECK(v[0] == 0xA5);
    setup_at(h, 240, 16, there, 0x18050000);
    CHECK(u.bind(h) == pica::kNumRegs);
    CHECK(memcmp(v, ref, out_bytes) == 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    CHECK(glGetError() == GL_NO_ERROR);
  }

  // A value other than 1, or a mask other than 0xF, stops.
  pica::Gpu v;
  v.set_renderer(&t);
  v.begin_frame(4);
  put(v, 0x111, 0);
  CHECK(line_is(v.status(), "pica: STOP FRAMEBUFFER_FLUSH (0x111) frame 4"));
  pica::Gpu m;
  m.set_renderer(&t);
  put(m, 0x110, 1, 0x1);
  CHECK(line_is(m.status(), "pica: STOP FRAMEBUFFER_INVALIDATE (0x110) frame 0"));
  return pass("targets");
}
