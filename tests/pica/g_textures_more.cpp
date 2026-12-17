// The texture cache's A4 and IA4 formats through textures::Cache::bind in a headless GLES 3.2
// context. The decoders' own checks are in t_texture, and this program adds the path the replay
// takes: the cache decodes every mipmap level from the bytes after the one before (A4's level 0
// is half a byte a pixel, IA4's one) and uploads it with GL's row order. A reverted decoder, a
// wrong nibble order or a wrong size per pixel in the cache changes a texel read back here.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "texture.h"
#include "textures.h"
#include "texunit.h"

namespace {

uint8_t vram[pica::kVramBytes];

// Level `level` of GL texture `texture`, read back through a framebuffer: GL's rows from t = 0.
void read_level(GLuint texture, uint32_t level, uint32_t w, uint32_t h, uint8_t* out) {
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, GLint(level));
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  glReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, out);
  glDeleteFramebuffers(1, &fbo);
}

GLuint bound(uint32_t unit) {
  GLint t = 0;
  glActiveTexture(GL_TEXTURE0 + unit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
  glActiveTexture(GL_TEXTURE0);
  return GLuint(t);
}

pica::TexUnit unit(uint32_t addr, uint32_t format, uint32_t w, uint32_t h, uint32_t levels) {
  pica::TexUnit t = {};
  t.addr = addr, t.format = format, t.width = w, t.height = h, t.levels = levels;
  for (uint32_t l = 0; l < levels; ++l)
    t.bytes += uint32_t(pica::texture_bytes(format, w >> l, h >> l));
  return t;
}

// The value of pixel (x, y) of level l: a byte for IA4, a nibble for A4, different by place.
uint32_t value(uint32_t l, uint32_t x, uint32_t y) { return (x * 37 + y * 11 + l * 5 + 3) & 255; }

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  const uint32_t at = 0x18040000;
  uint8_t* mem = vram + (at - pica::kVramPhysical);
  static uint8_t px[16 * 16 * 4];

  // IA4, 16 x 16 and 8 x 8: a byte a pixel in the tile order, grey from bits 4-7, alpha from 0-3.
  {
    textures::Cache cache;
    memset(mem, 0xEE, 16 * 16 + 8 * 8);
    uint8_t* p = mem;
    for (uint32_t l = 0; l < 2; ++l) {
      const uint32_t w = 16 >> l;
      for (uint32_t y = 0; y < w; ++y)
        for (uint32_t x = 0; x < w; ++x) p[pica::tiled_index(x, y, w)] = uint8_t(value(l, x, y));
      p += w * w;
    }
    const pica::TexUnit t = unit(at, pica::kTexIA4, 16, 16, 2);
    CHECK(t.bytes == 16 * 16 + 8 * 8);
    CHECK(cache.bind(0, t, mem) == pica::kNumRegs && cache.decodes() == 1);
    for (uint32_t l = 0; l < 2; ++l) {
      const uint32_t w = 16 >> l;
      read_level(bound(0), l, w, w, px);
      for (uint32_t r = 0; r < w; ++r)  // GL's row r is the memory's row w - 1 - r
        for (uint32_t x = 0; x < w; ++x) {
          const uint32_t v = value(l, x, w - 1 - r);
          const uint8_t* q = px + 4 * (w * r + x);
          CHECK(q[0] == (v >> 4) * 17 && q[1] == (v >> 4) * 17 && q[2] == (v >> 4) * 17 &&
                q[3] == (v & 15) * 17);
        }
    }
  }

  // A4, 16 x 16 and 8 x 8: two pixels to a byte, the even memory position in bits 0-3,
  // black, the nibble x 0x11 as alpha; level 1 starts at byte 128.
  {
    textures::Cache cache;
    memset(mem, 0xEE, 16 * 16 / 2 + 8 * 8 / 2);
    uint8_t* p = mem;
    for (uint32_t l = 0; l < 2; ++l) {
      const uint32_t w = 16 >> l;
      for (uint32_t y = 0; y < w; ++y)
        for (uint32_t x = 0; x < w; ++x) {
          const uint32_t i = pica::tiled_index(x, y, w), n = value(l, x, y) & 15;
          p[i / 2] = uint8_t(i % 2 ? (p[i / 2] & 0x0F) | n << 4 : (p[i / 2] & 0xF0) | n);
        }
      p += w * w / 2;
    }
    const pica::TexUnit t = unit(at, pica::kTexA4, 16, 16, 2);
    CHECK(t.bytes == 16 * 16 / 2 + 8 * 8 / 2);
    CHECK(cache.bind(0, t, mem) == pica::kNumRegs && cache.decodes() == 1);
    for (uint32_t l = 0; l < 2; ++l) {
      const uint32_t w = 16 >> l;
      read_level(bound(0), l, w, w, px);
      for (uint32_t r = 0; r < w; ++r)
        for (uint32_t x = 0; x < w; ++x) {
          const uint8_t* q = px + 4 * (w * r + x);
          CHECK(q[0] == 0 && q[1] == 0 && q[2] == 0 && q[3] == (value(l, x, w - 1 - r) & 15) * 17);
        }
    }
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("textures_more");
}
