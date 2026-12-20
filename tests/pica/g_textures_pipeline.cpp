// The replay's textures through pipeline::Pipeline (runtime/pica/replay/pipeline.h) in a
// headless GLES 3.2 context, on an 8x8 RGBA8 texture we wrote: a textured draw samples the rows
// uploaded so that GL's t = 0 is the last row in memory, the texture units' GLSL is made again
// when its inputs change, wrap values 6 and 7 repeat each axis, clamp to border samples the
// border colour on S and a border colour change between draws changes it, a memory write through
// the pipeline drops the decoded texture, and each stop of a texture read and of the blend is
// named in the register's order.
#include <GLES3/gl32.h>

#include <unistd.h>

#include "egl.h"
#include "pipeline.h"
#include "texture.h"
#include "vsh_test.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

// An 8x8 RGBA8 texture at `pa`: texel (x, y), y the row in memory, is R = 16x + y, G = 32y,
// B = 7, A = 0xFF, stored as the bytes A, B, G, R at the tiled index.
void rgba8(uint32_t pa) {
  for (uint32_t y = 0; y < 8; ++y)
    for (uint32_t x = 0; x < 8; ++x) {
      uint8_t* p = mem(pa) + 4 * pica::tiled_index(x, y, 8);
      p[0] = 0xFF, p[1] = 7, p[2] = uint8_t(32 * y), p[3] = uint8_t(16 * x + y);
    }
}

// A quad over a 16x16 target, o0 the position, o1 the colour, with an output map that makes
// texcoord0 o2.xy, and stage 0 replacing with texture 0.
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, 0x18020000 >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
    {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
    {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
    {0x041, 0x420000}, {0x043, 0x420000}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x0F00},
    {0x100, 0x00E40100}, {0x101, 0x01010000},
    {0x0C0, 0x00030003}, {0x080, 0x00011001}, {0x064, 1}, {0x082, 8u << 16 | 8}, {0x083, 0},
    {0x084, 0}, {0x085, 0x18040000 >> 3}, {0x08E, pica::kTexRGBA8}};

void draw(pica::Gpu& g, pipeline::Pipeline& p, bool three_units = false) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
  if (three_units) {
    // Units 1 and 2 on the same image, with the same steps as unit 0; stage 0 RGB
    // Modulate(texture 0, texture 1), alpha Replace(texture 2) reads all three units.
    for (uint32_t n = 1; n < 3; ++n) {
      put(g, pica::texunit_reg(n, 0), 0);
      put(g, pica::texunit_reg(n, 1), 8u << 16 | 8);
      put(g, pica::texunit_reg(n, 2), 0);
      put(g, pica::texunit_reg(n, 3), 0);
      put(g, pica::texunit_reg(n, 4), (pica::kVramPhysical + 0x40000) >> 3);
      put(g, pica::texunit_reg(n, 5), pica::kTexRGBA8);
    }
    put(g, 0x080, 0x00011007);
    put(g, 0x0C0, 0x00050043);
    put(g, 0x0C2, 0x00000001);
  }
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0),
                           f1(kMov, o(2), v(1), 0, 0),
                           three_units ? f1(kMov, o(3), v(1), 0, 0) : kEnd,
                           f1(kMov, o(4), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, three_units ? 6 : 4, &d, 1);
  config(g, 0, 0, three_units ? 5 : 3, kMap);
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  uint8_t px[32 * 16 * 4];

  // Through the pipeline: an 8x8 RGBA8 texture over the 16x16 quad (texcoords 0..1 from the
  // colour attribute's x, y), then each stop of a texture read in its order.
  {
    const uint16_t quad_index[6] = {0, 1, 2, 0, 2, 3};
    memcpy(mem(0x18010100), quad_index, sizeof quad_index);
    const float quad[4][8] = {{-1, -1, -0.5f, 1, 0, 0, 0, 1}, {1, -1, -0.5f, 1, 1, 0, 0, 1},
                              {1, 1, -0.5f, 1, 1, 1, 0, 1}, {-1, 1, -0.5f, 1, 0, 1, 0, 1}};
    memcpy(mem(0x18010200), quad, sizeof quad);
    rgba8(0x18040000);
    targets::Targets tg(vram);
    pipeline::Pipeline p(tg, vram, fcram);
    pica::Gpu g;
    draw(g, p);
    CHECK(g.status().stop == pica::Stop::kNone && p.textures().decodes() == 1);
    // Pixel (x, y) of the buffer, GL row y, samples texel (x / 2, 7 - y / 2) of memory.
    glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (uint32_t y = 0; y < 16; ++y)
      for (uint32_t x = 0; x < 16; ++x) {
        const uint8_t* q = px + 4 * (16 * y + x);
        CHECK(q[0] == 16 * (x / 2) + (7 - y / 2) && q[1] == 32 * (7 - y / 2) && q[2] == 7);
      }
    // The texture units' GLSL is made again only when what it is made from changes, and the
    // program cache holds the last text's hash. A draw whose texcoord0 comes from o2.yx instead
    // of o2.xy (the same units, the same vertex shader) has its own text and program: pixel
    // (x, y) samples texel (y / 2, 7 - x / 2), the texture turned.
    {
      pica::Gpu h;
      const uint32_t made = p.programs().size();
      draw(h, p);
      CHECK(h.status().stop == pica::Stop::kNone && p.programs().size() == made);
      put(h, 0x052, 0x1F100C0D);  // o2: x texcoord0 v, y texcoord0 u
      put(h, 0x25F, 1);
      put(h, 0x22F, 1);
      CHECK(h.status().stop == pica::Stop::kNone && p.programs().size() == made + 1);
      glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
      for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) {
          const uint8_t* q = px + 4 * (16 * y + x);
          CHECK(q[0] == 16 * (y / 2) + (7 - x / 2) && q[1] == 32 * (7 - x / 2) && q[2] == 7);
        }
      // And back: the first program again, no new one.
      put(h, 0x052, kMap[2]);
      put(h, 0x25F, 1);
      put(h, 0x22F, 1);
      CHECK(h.status().stop == pica::Stop::kNone && p.programs().size() == made + 1);
      glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(px[4 * (16 * 3 + 12)] == 16 * 6 + 6 && px[4 * (16 * 3 + 12) + 1] == 32 * 6);
    }
    // Wrap values 6 and 7 are repeat, each axis by its own field
    // (runtime/pica/texunit.cpp): texcoords -1..1 over the 16x16 quad, so pixel (x, y) samples
    // u = (x + 0.5) / 8 - 1, texel index floor(8u) = x - 8, which repeat makes x mod 8. PARAM
    // 0x00007700 (S = T = 7): pixel (x, y) shows texel (x mod 8, 7 - y mod 8) of memory. PARAM
    // 0x00006000 (S = 6, T = 0 clamp to edge): the rows whose v is below 0 (GL rows 0-7) take
    // v's texel row 0, memory row 7.
    {
      const float wide[4][8] = {{-1, -1, -0.5f, 1, -1, -1, 0, 1}, {1, -1, -0.5f, 1, 1, -1, 0, 1},
                                {1, 1, -0.5f, 1, 1, 1, 0, 1}, {-1, 1, -0.5f, 1, -1, 1, 0, 1}};
      memcpy(mem(0x18010200), wide, sizeof wide);
      const uint32_t params[2] = {0x00007700, 0x00006000};
      for (const uint32_t param : params) {
        pica::Gpu h;
        draw(h, p);
        put(h, 0x083, param);
        put(h, 0x25F, 1);
        put(h, 0x22F, 1);
        CHECK(h.status().stop == pica::Stop::kNone);
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
        uint32_t wrong = 0;
        for (uint32_t y = 0; y < 16; ++y)
          for (uint32_t x = 0; x < 16; ++x) {
            const uint8_t* q = px + 4 * (16 * y + x);
            const uint32_t tx = x % 8, ty = param == 0x00007700 || y >= 8 ? 7 - y % 8 : 7;
            wrong += q[0] != 16 * tx + ty || q[1] != 32 * ty || q[2] != 7;
          }
        if (wrong != 0) printf("PARAM 0x%08X: %u pixels wrong\n", param, wrong);
        CHECK(wrong == 0);
      }
      memcpy(mem(0x18010200), quad, sizeof quad);
    }
    // Clamp to border on S (wrap 1, 0x00001000) and clamp to edge on T: the same wide quad's
    // left half has u < 0, which returns the border colour; the right half is inside [0, 1) and
    // samples the texture. The colour is BORDER_COLOR (0x081, bits 0-7 R, 8-15 G, 16-23 B,
    // 24-31 A); changing it between draws updates the pixels and counts as sampler state.
    {
      const float wide[4][8] = {{-1, -1, -0.5f, 1, -1, -1, 0, 1}, {1, -1, -0.5f, 1, 1, -1, 0, 1},
                                {1, 1, -0.5f, 1, 1, 1, 0, 1}, {-1, 1, -0.5f, 1, -1, 1, 0, 1}};
      memcpy(mem(0x18010200), wide, sizeof wide);
      pica::Gpu h;
      draw(h, p);
      CHECK(h.status().stop == pica::Stop::kNone);
      put(h, 0x083, 0x00001000);
      put(h, 0x081, 0x802040E0);  // R E0, G 40, B 20, A 80
      put(h, 0x25F, 1);
      put(h, 0x22F, 1);
      CHECK(h.status().stop == pica::Stop::kNone);
      glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
      uint8_t right[4] = {};
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) {
          const uint8_t* q = px + 4 * (16 * y + x);
          if (x < 8) {
            wrong += q[0] != 0xE0 || q[1] != 0x40 || q[2] != 0x20 || q[3] != 0x80;
          } else if (y == 8 && x == 8) {
            memcpy(right, q, 4);
          }
        }
      CHECK(wrong == 0);
      const uint32_t made = p.programs().size();
      const uint32_t before = p.textures().sampler_calls();
      put(h, 0x081, 0x40C08020);  // R 20, G 80, B C0, A 40
      put(h, 0x25F, 1);
      put(h, 0x22F, 1);
      CHECK(h.status().stop == pica::Stop::kNone && p.programs().size() == made);
      CHECK(p.textures().sampler_calls() == before + 1);
      glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
      wrong = 0;
      for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) {
          const uint8_t* q = px + 4 * (16 * y + x);
          if (x < 8)
            wrong += q[0] != 0x20 || q[1] != 0x80 || q[2] != 0xC0 || q[3] != 0x40;
          else if (y == 8 && x == 8)
            wrong += memcmp(q, right, 4) != 0;
        }
      CHECK(wrong == 0);
      memcpy(mem(0x18010200), quad, sizeof quad);
    }
    // All three texture units read: the texture text outgrows the old fixed buffers, and the
    // draw still reaches the colour buffer.
    {
      pica::Gpu h;
      const uint32_t made = p.programs().size();
      draw(h, p, true);
      CHECK(h.status().stop == pica::Stop::kNone && p.programs().size() == made + 1);
      glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
      CHECK(px[4 * (16 * 3 + 12) + 3] == 0xFF);
    }
    // A MEMORY-like write through the pipeline drops it; the next draw decodes again.
    p.written(0x18040000 + 100, 4);
    CHECK(p.textures().size() == 0);

    struct Case {
      uint32_t reg, value;
      const char* line;
    };
    const Case cases[] = {
        // texture 3 on (a unit that is off stops nothing)
        {0x080, 0x00011401, "pica: STOP TEXUNIT_CONFIG (0x080) frame 0"},
        {0x08E, 14, "pica: STOP TEXUNIT0_TYPE (0x08E) frame 0"},
        {0x052, 0x1F101F0C, "pica: STOP SH_OUTMAP_O0 (0x050) frame 0"},
        {0x085, 0x18600000 >> 3, "pica: STOP TEXUNIT0_ADDR1 (0x085) frame 0"},
        {0x085, 0x27FFFF80 >> 3, "pica: STOP TEXUNIT0_ADDR1 (0x085) frame 0"},
        {0x101, 0x01010005, "pica: STOP BLEND_FUNC (0x101) frame 0"},  // equation 5
    };
    for (const Case& k : cases) {
      pica::Gpu h;
      draw(h, p);
      CHECK(h.status().stop == pica::Stop::kNone);
      put(h, k.reg, k.value);
      put(h, 0x25F, 1);
      put(h, 0x22F, 1);
      if (!line_is(h.status(), k.line)) printf("register 0x%03X\n", k.reg);
      CHECK(line_is(h.status(), k.line));
    }
  }

  CHECK(glGetError() == GL_NO_ERROR);
  return pass("textures_pipeline");
}
