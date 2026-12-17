// The renderer's deferral (runtime/pica/replay/pipeline.h kLeverDirect, calls.h):
// with repeats held, a draw's GL calls are listed and made back to back at the next flush point.
// Each case runs the same sequence of textured draws through a Pipeline with the lever and one
// without, and the pictures must be equal byte for byte; each also shows that the lever listed
// draws (deferred_draws()), so that an equal picture is not two runs of the direct path:
// - the frame's end (draw_held()) makes the listed draws: before it the buffer holds none (the
//   direct path's holds its first);
// - a texture's memory written between two listed draws (a MEMORY record, Pipeline::written):
//   the first draw is made with the texture as it was before the cache drops it;
// - another colour buffer bound between two listed draws (Targets::bind): each draw lands in its
//   own buffer;
// - a read-back of the buffer (a TextureCopy's source, Targets::sync) after listed draws: the
//   write-back holds them;
// - more vertex bytes in one frame than the stream holds (Pipeline::reserve gives it a new
//   store): the listed draws read their arrays from the store they were written to;
// - a colour buffer held already bound again after listed draws into another one (Targets::bind
//   on another framebuffer object without a load): the listed draws land in the other buffer.
#include <GLES3/gl32.h>
#include <stdlib.h>
#include <string.h>

#include "egl.h"
#include "pipeline.h"
#include "targets.h"
#include "texture.h"
#include "vsh_test.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

constexpr uint32_t kColour = 0x18020000, kOther = 0x18050000, kTexture = 0x18040000;
constexpr uint32_t kBig = 0x18200000;  // the stream case's vertex array: 65536 vertices of 32 bytes

// An 8x8 RGBA8 texture at `pa` (g_textures' pattern, `seed` added to R): texel (x, y) is
// R = 16x + y + seed, G = 32y, B = 7, A = 0xFF, stored A, B, G, R at the tiled index.
void rgba8(uint32_t pa, uint8_t seed) {
  for (uint32_t y = 0; y < 8; ++y)
    for (uint32_t x = 0; x < 8; ++x) {
      uint8_t* p = mem(pa) + 4 * pica::tiled_index(x, y, 8);
      p[0] = 0xFF, p[1] = 7, p[2] = uint8_t(32 * y), p[3] = uint8_t(16 * x + y + seed);
    }
}

// g_textures' setup: a 16x16 RGBA8 colour buffer at kColour, stage 0 replacing with texture 0
// (8x8 RGBA8 at kTexture), o0 = v0 the position, o1 = o2 = v1 the colour and texcoord0; the
// indices at 0x18010100 (count `count`), the vertices at 0x18010000 + `vertex_offset`, 32 bytes
// each.
void setup(pica::Gpu& g, pipeline::Pipeline& p, uint32_t count, uint32_t vertex_offset) {
  const uint32_t regs[][2] = {
      {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
      {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, kColour >> 3}, {0x11C, 0x18030000 >> 3},
      {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
      {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, count},
      {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
      {0x203, vertex_offset}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
      {0x041, 0x420000}, {0x043, 0x420000}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x0F00},
      {0x100, 0x00E40100}, {0x101, 0x01010000},
      {0x0C0, 0x00030003}, {0x080, 0x00011001}, {0x064, 1}, {0x082, 8u << 16 | 8}, {0x083, 0},
      {0x084, 0}, {0x085, kTexture >> 3}, {0x08E, pica::kTexRGBA8}};
  g.set_renderer(&p);
  for (const auto& r : regs) put(g, r[0], r[1]);
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                           f1(kMov, o(2), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 4, &d, 1);
  config(g, 0, 0, 3, kMap);
}

// A quad over clip [x0, x1] x [y0, y1], texcoords 0..1, as vertices 0-3 at `pa`.
void quad(uint32_t pa, float x0, float x1, float y0, float y1) {
  const float q[4][8] = {{x0, y0, -0.5f, 1, 0, 0, 0, 1}, {x1, y0, -0.5f, 1, 1, 0, 0, 1},
                         {x1, y1, -0.5f, 1, 1, 1, 0, 1}, {x0, y1, -0.5f, 1, 0, 1, 0, 1}};
  memcpy(mem(pa), q, sizeof q);
}

void kick(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

struct Result {
  uint8_t px[16 * 16 * 4];     // the bound buffer after draw_held()
  uint8_t before[16 * 16 * 4];  // the same before it (the frame-end case)
  uint8_t a[16 * 16 * 4], b[16 * 16 * 4];  // kColour's and kOther's memory (written back)
  uint64_t deferred;
  bool ok;
};

enum Case { kFrameEnd, kTextureWritten, kOtherBuffer, kReadBack, kStream, kBack };

Result run(Case which, bool lever) {
  memset(vram, 0, sizeof vram);
  const uint16_t index[9] = {0, 1, 2, 0, 2, 3, 65535, 65535, 65535};
  memcpy(mem(0x18010100), index, sizeof index);
  rgba8(kTexture, 0);
  pipeline::levers = lever ? 0 : pipeline::kLeverDirect;  // `lever`: the deferral (the default)
  Result r = {};
  r.ok = true;
  {
    targets::Targets tg(vram);
    pipeline::Pipeline p(tg, vram, fcram);
    p.hold_repeats();
    pica::Gpu g;
    const bool stream = which == kStream;
    setup(g, p, stream ? 9 : 6, stream ? kBig - 0x18010000 : 0x200);
    auto ok = [&g, &r] { r.ok = r.ok && g.status().stop == pica::Stop::kNone; };
    switch (which) {
      case kFrameEnd:
        quad(0x18010200, -1, 0, -1, 1);
        kick(g);
        quad(0x18010200, 0, 1, -1, 0);
        p.written(0x18010200, 128);
        kick(g);
        ok();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, r.before);
        break;
      case kTextureWritten:
        quad(0x18010200, -1, 0, -1, 1);
        kick(g);
        rgba8(kTexture, 100);  // a MEMORY record over the texture
        p.written(kTexture, 8 * 8 * 4);
        quad(0x18010200, 0, 1, -1, 1);
        p.written(0x18010200, 128);
        kick(g);
        ok();
        break;
      case kOtherBuffer:
        quad(0x18010200, -1, 0, -1, 1);
        kick(g);
        put(g, 0x111, 1);  // FRAMEBUFFER_FLUSH before the colour buffer moves
        put(g, 0x11D, kOther >> 3);
        put(g, 0x11C, 0x18060000 >> 3);
        quad(0x18010200, 0, 1, -1, 1);
        p.written(0x18010200, 128);
        kick(g);
        put(g, 0x111, 1);
        ok();
        break;
      case kBack:
        // kColour's left half, kOther's right half (loaded: a flush), then kColour again, held
        // still (no load): its top right quarter. kOther's draw is listed at that bind.
        quad(0x18010200, -1, 0, -1, 1);
        kick(g);
        put(g, 0x111, 1);
        put(g, 0x11D, kOther >> 3);
        put(g, 0x11C, 0x18060000 >> 3);
        quad(0x18010200, 0, 1, -1, 1);
        p.written(0x18010200, 128);
        kick(g);
        put(g, 0x111, 1);
        put(g, 0x11D, kColour >> 3);
        put(g, 0x11C, 0x18030000 >> 3);
        quad(0x18010200, 0, 1, 0, 1);
        p.written(0x18010200, 128);
        kick(g);
        put(g, 0x111, 1);
        ok();
        break;
      case kReadBack:
        quad(0x18010200, -1, 0, -1, 1);
        kick(g);
        quad(0x18010200, 0, 1, 0, 1);
        p.written(0x18010200, 128);
        kick(g);
        put(g, 0x111, 1);
        ok();
        // A reader of the colour buffer's memory through Targets::sync: the write-back holds
        // both draws; the memory is cleared after, as a copy leaves it.
        r.ok = r.ok && tg.sync(kColour, 16 * 16 * 4, false);
        memcpy(r.a, mem(kColour), sizeof r.a);
        memset(mem(kColour), 0, sizeof r.a);
        break;
      case kStream:
        // 9 draws of 2 MiB of arrays each (indices 0-3 and 65535): the 16 MiB vertex stream gets
        // a new store at the 8th; each draw a quad of its own in a 3 x 3 grid.
        for (uint32_t k = 0; k < 9 && r.ok; ++k) {
          const float x0 = -1 + float(k % 3) * 2 / 3.0f, y0 = -1 + float(k / 3) * 2 / 3.0f;
          quad(kBig, x0, x0 + 2 / 3.0f, y0, y0 + 2 / 3.0f);
          p.written(kBig, 128);
          kick(g);
          ok();
        }
        break;
    }
    r.ok = r.ok && p.draw_held();
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, r.px);
    const bool two = which == kOtherBuffer || which == kBack;
    if (two)
      r.ok = r.ok && tg.sync(kColour, 16 * 16 * 4, false) && tg.sync(kOther, 16 * 16 * 4, false);
    if (two) {
      memcpy(r.a, mem(kColour), sizeof r.a);
      memcpy(r.b, mem(kOther), sizeof r.b);
    }
    r.ok = r.ok && glGetError() == GL_NO_ERROR;
    r.deferred = p.deferred_draws();
  }
  pipeline::levers = 0;
  return r;
}

// Bytes of `n` that are not 0, and pixels that differ between two pictures.
uint32_t drawn(const uint8_t* px, uint32_t n) {
  uint32_t k = 0;
  for (uint32_t i = 0; i < n; ++i) k += px[i] != 0;
  return k;
}
uint32_t pixels(const uint8_t* px) {
  uint32_t k = 0;
  for (uint32_t i = 0; i < 16 * 16; ++i) k += px[4 * i] != 0 || px[4 * i + 1] != 0 || px[4 * i + 2] != 0 || px[4 * i + 3] != 0;
  return k;
}
uint32_t differ(const uint8_t* a, const uint8_t* b) {
  uint32_t k = 0;
  for (uint32_t i = 0; i < 16 * 16; ++i) k += memcmp(a + 4 * i, b + 4 * i, 4) != 0;
  return k;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  const char* names[] = {"frame end", "texture written", "other buffer", "read-back", "stream",
                         "held buffer again"};
  for (int c = kFrameEnd; c <= kBack; ++c) {
    Result* on = static_cast<Result*>(malloc(sizeof(Result)));
    Result* off = static_cast<Result*>(malloc(sizeof(Result)));
    *on = run(Case(c), true);
    *off = run(Case(c), false);
    const uint32_t d = differ(on->px, off->px), da = differ(on->a, off->a),
                   db = differ(on->b, off->b);
    printf("%s: ok %d/%d, deferred %llu/%llu draws, pixels differing %u, memory %u + %u\n",
           names[c], on->ok, off->ok, (unsigned long long)on->deferred,
           (unsigned long long)off->deferred, d, da, db);
    CHECK(on->ok && off->ok);
    CHECK(on->deferred >= 2 && off->deferred == 0);
    CHECK(d == 0 && da == 0 && db == 0);
    CHECK(drawn(off->px, sizeof off->px) != 0 || c == kOtherBuffer || c == kReadBack || c == kBack);
    if (c == kFrameEnd) {
      // Listed, not made, until the frame's end; the direct path made the first draw at once
      // (the second, the last, is held for repeats on both paths).
      CHECK(drawn(on->before, sizeof on->before) == 0 && pixels(off->before) == 128);
    }
    if (c == kTextureWritten) {
      // The left half shows the texture as it was (R of texel 0 at pixel 0 is 7: y 7, seed 0),
      // the right half as it is now (R + 100).
      CHECK(off->px[0] == 7 && off->px[4 * 15] == 16 * 7 + 7 + 100);
    }
    if (c == kOtherBuffer) {
      // Each buffer holds its own draw, half of its 256 pixels: the left half in kColour, the
      // right half in kOther (every texel's alpha is 0xFF).
      CHECK(pixels(off->a) == 128 && pixels(off->b) == 128);
    }
    if (c == kReadBack) CHECK(drawn(off->a, sizeof off->a) != 0);
    if (c == kBack) {
      // kColour: its left half and its top right quarter; kOther: its right half.
      CHECK(pixels(off->a) == 128 + 64 && pixels(off->b) == 128);
    }
    free(on);
    free(off);
  }
  printf("PASS defer\n");
  return 0;
}
