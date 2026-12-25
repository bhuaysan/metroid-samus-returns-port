// A TextureCopy from a held colour buffer in GL (runtime/pica/replay/targets.h,
// Targets::texture_copy, and textures.h, Cache::bind): a 240x400 buffer copied as rows of tiles
// into a 256x512 RGBA8 texture (input line 0x1E0 x 16 bytes, no gap; output line the same, gap
// 0x20 x 16 bytes: a row of 30 tiles in a row of 32). Drawn into, flushed, copied, sampled: the
// texture's texels and, after a reader of its memory, the memory equal those of the CPU path
// (write-back, copy, decode), at 1x and at 2/1 (native_screens, twice_screens), and the GL path
// reads nothing back for the copy and the texture. A copy of another shape runs on the CPU.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"
#include "textures.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kColour = 0x18300000, kDepth = 0x18400000, kTex = 0x18500000;
constexpr uint32_t kTexBytes = 256 * 512 * 4;
const pica::TextureCopy kCopy = {240 * 400 * 4, 0x000001E0, 0x002001E0, 0xC};

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g) {
  const uint32_t dim = 1u << 24 | (400 - 1) << 12 | 240;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

// Colour memory pixel (x, r): R x, G r & 0xFF, B 0x50 | r >> 8, A 0x80 (VRAM bytes A, B, G, R);
// the texture's memory i * 7 at byte i; depth 0.
void fill() {
  for (uint32_t r = 0; r < 400; ++r)
    for (uint32_t x = 0; x < 240; ++x) {
      const uint8_t c[4] = {0x80, uint8_t(0x50 | r >> 8), uint8_t(r), uint8_t(x)};
      memcpy(mem(kColour) + 4 * size_t(pica::tiled_index(x, r, 240)), c, 4);
    }
  memset(mem(kDepth), 0, 240 * 400 * 4);
  for (uint32_t i = 0; i < kTexBytes; ++i) mem(kTex)[i] = uint8_t(i * 7);
}

pica::TexUnit texture() {
  pica::TexUnit t = {};
  t.addr = kTex, t.bytes = kTexBytes, t.format = 0, t.width = 256, t.height = 512, t.levels = 1;
  return t;
}

// GL level 0 of `texture`, 256 x 512, into `texels`.
void read_texture(uint32_t texture, uint32_t* texels) {
  GLuint fbo = 0;
  GLint was = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  glReadPixels(0, 0, 256, 512, GL_RGBA, GL_UNSIGNED_BYTE, texels);
  glBindFramebuffer(GL_FRAMEBUFFER, GLuint(was));
  glDeleteFramebuffers(1, &fbo);
  CHECK(glGetError() == GL_NO_ERROR);
}

uint64_t reads() { return profile::count[profile::kReadColour]; }

// One run: a draw over memory rows 0-15, x 0-23 (colour 0x10203040, R 0x10), a flush, the copy
// (on the CPU when `cpu`, as the replay runs it: the source synced, copied, the cache told), the
// texture sampled into `texels`, then a reader of its memory: the memory into `out`.
void run(bool twice, bool cpu, uint32_t* texels, uint8_t* out) {
  targets::native_screens = targets::twice_screens = twice;
  fill();
  pica::Gpu g;
  targets::Targets t(vram);
  textures::Cache cache;
  t.watch(&cache);
  cache.copies_from(&t);
  g.set_renderer(&t);
  setup(g);
  CHECK(t.bind(g) == pica::kNumRegs);
  const uint32_t k = t.bound_gl_height() / 400;
  CHECK(k == (twice ? 2u : 1u) && t.bound_gl_width() == 240 * k);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, GLint(400 - 16) * GLint(k), 24 * GLint(k), 16 * GLint(k));
  glClearColor(0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  put(g, 0x111, 1);

  uint32_t in_bytes = 0, out_bytes = 0;
  CHECK(pica::texture_copy_sizes(kCopy, &in_bytes, &out_bytes));
  CHECK(in_bytes == 240 * 400 * 4 && out_bytes == 49 * 8192 + 7680);
  const uint64_t before = reads();
  bool done = false;
  if (cpu) {
    CHECK(t.sync(kColour, in_bytes, false));  // written back: no longer the GL path's source
    CHECK(reads() == before + 1);
  }
  CHECK(t.texture_copy(kCopy, kColour, in_bytes, kTex, out_bytes, &done));
  CHECK(done == !cpu);
  if (cpu) {
    CHECK(t.sync(kTex, out_bytes, true));
    pica::texture_copy(kCopy, mem(kColour), mem(kTex));
    cache.written(kTex, out_bytes);
  }
  const pica::TexUnit tu = texture();
  CHECK(t.sync(kTex, kTexBytes, false, nullptr, &tu));
  CHECK(cache.copy_due(tu) == !cpu);
  CHECK(cache.bind(0, tu, mem(kTex)) == pica::kNumRegs);
  CHECK(!cache.copy_due(tu));
  CHECK(cache.copies() == (cpu ? 0u : 1u));
  CHECK(cache.decodes() == 1);
  // The GL path read nothing back for the copy and the texture.
  if (!cpu) CHECK(reads() == before);
  read_texture(cache.bound(0), texels);
  // A second bind takes nothing again.
  CHECK(cache.bind(0, tu, mem(kTex)) == pica::kNumRegs && cache.copies() == (cpu ? 0u : 1u));
  // A read just past the copy leaves it pending. Its last byte alone must fetch it.
  if (!cpu) {
    CHECK(t.sync(kTex + out_bytes, 1, false));
    CHECK(reads() == before && cache.size() == 1);
    CHECK(t.sync(kTex + out_bytes - 1, 1, false));
    CHECK(reads() == before + 1 && cache.size() == 0);
  }
  // A reader of the texture's memory that is not this texture: the copy reaches memory.
  CHECK(t.sync(kTex, kTexBytes, false));
  CHECK(reads() == before + 1);
  memcpy(out, mem(kTex), kTexBytes);
  // A texture that takes it was told: dropped, decoded again from memory at its next use.
  if (!cpu) CHECK(cache.size() == 0);
  CHECK(t.finish());
  targets::native_screens = targets::twice_screens = false;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  profile::reset();
  profile::on = true;
  static uint32_t cpu_texels[256 * 512], gl_texels[256 * 512];
  static uint8_t cpu_mem[kTexBytes], gl_mem[kTexBytes];

  for (int twice = 0; twice < 2; ++twice) {
    run(twice == 1, true, cpu_texels, cpu_mem);
    run(twice == 1, false, gl_texels, gl_mem);
    CHECK(memcmp(cpu_texels, gl_texels, sizeof gl_texels) == 0);
    CHECK(memcmp(cpu_mem, gl_mem, sizeof gl_mem) == 0);
    // By hand: GL row y of the texture is memory row 511 - y; memory rows 0-399, x 0-239 are the
    // buffer's. The drawn corner, a pixel of the pattern, and a gap texel (x 240) and a row below
    // the copy (memory row 400) as memory had them (not the buffer's).
    CHECK(gl_texels[(511 - 3) * 256 + 5] == 0x40302010u);
    const uint32_t r = 300, x = 100;
    CHECK(gl_texels[(511 - r) * 256 + x] == (0x80000000u | (0x50u | r >> 8) << 16 | (r & 0xFF) << 8 | x));
    CHECK(gl_texels[(511 - 10) * 256 + 240] != 0x40302010u);
    CHECK((gl_texels[(511 - 400) * 256 + 5] >> 24) != 0x80u || (gl_texels[(511 - 400) * 256 + 5] & 0xFF) != 5u);
    // The gaps' bytes and the rows after the copy are the texture's own pattern.
    CHECK(gl_mem[7680] == uint8_t(7680 * 7) && gl_mem[kTexBytes - 1] == uint8_t((kTexBytes - 1) * 7));
  }

  // Another shape (an output line twice as wide as a row of tiles): not in GL.
  {
    fill();
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g);
    CHECK(t.bind(g) == pica::kNumRegs);
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    put(g, 0x111, 1);
    const pica::TextureCopy wide = {240 * 400 * 4, 0x000001E0, 0x000003C0, 0xC};
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::texture_copy_sizes(wide, &in_bytes, &out_bytes));
    bool done = true;
    CHECK(t.texture_copy(wide, kColour, in_bytes, kTex, out_bytes, &done));
    CHECK(!done);
    CHECK(t.finish());
  }
  glFinish();
  return pass("texture_copy");
}
