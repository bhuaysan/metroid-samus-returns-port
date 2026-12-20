// The texture units' registers (runtime/pica/texunit.h) on register values: the decoded setup
// (the border colour of each unit too), the wraps 0-3 accepted including clamp to border on
// either axis and wrap 4 still stopping, the LOD bias as a fixed1.4.8 two's complement number,
// every stop in its order and on each unit's own registers, the coordinates each unit reads, and
// the GLSL text of pica_texture<N>().
#include <string.h>

#include "texture.h"
#include "texunit.h"
#include "vsh_test.h"

using namespace vt;

namespace {

// A unit-0 setup: TEXUNIT_CONFIG 0x00011001 (bit 16, the cache clear, kept by the register
// file), LOD on, a 128x256 ETC1 texture in VRAM with three levels, linear
// filters, the linear mipmap filter, repeat on both axes, bias -1.
void setup_unit(pica::Gpu& g, uint32_t n) {
  put(g, 0x080, 0x00011000 | 1u << n);
  put(g, 0x064, 1);
  put(g, pica::texunit_reg(n, 0), 0xFF000000);
  put(g, pica::texunit_reg(n, 1), 128u << 16 | 256);
  put(g, pica::texunit_reg(n, 2), 0x01002226);
  put(g, pica::texunit_reg(n, 3), 0x00021F00);
  put(g, pica::texunit_reg(n, 4), 0x1848F600 >> 3);
  put(g, pica::texunit_reg(n, 5), pica::kTexETC1);
}

uint32_t config(const pica::Gpu& g, uint32_t n) {
  pica::TexUnit t;
  return pica::texunit_config(g, n, &t);
}

}  // namespace

int main() {
  // The registers of each unit (3dbrew's list: unit 0 at 0x081-0x08E, 1 at 0x091-0x096, 2 at
  // 0x099-0x09E).
  CHECK(pica::texunit_reg(0, 0) == 0x081 && pica::texunit_reg(0, 4) == 0x085 &&
        pica::texunit_reg(0, 5) == 0x08E);
  CHECK(pica::texunit_reg(1, 1) == 0x092 && pica::texunit_reg(1, 5) == 0x096);
  CHECK(pica::texunit_reg(2, 2) == 0x09B && pica::texunit_reg(2, 4) == 0x09D);

  // The setup, on each unit.
  for (uint32_t n = 0; n < 3; ++n) {
    pica::Gpu g;
    setup_unit(g, n);
    pica::TexUnit t;
    CHECK(pica::texunit_config(g, n, &t) == pica::kNumRegs);
    CHECK(t.addr == 0x1848F600 && t.format == pica::kTexETC1 && t.width == 128 && t.height == 256);
    CHECK(t.levels == 3 && t.min_level == 0 && t.bias == -1.0f);
    CHECK(t.bytes == pica::texture_bytes(pica::kTexETC1, 128, 256) +
                         pica::texture_bytes(pica::kTexETC1, 64, 128) +
                         pica::texture_bytes(pica::kTexETC1, 32, 64));
    CHECK(t.mag_linear && t.min_linear && t.mip_linear);
    CHECK(t.wrap_s == pica::kWrapRepeat && t.wrap_t == pica::kWrapRepeat);
    // BORDER_COLOR bits 0-7 R, 8-15 G, 16-23 B, 24-31 A (3dbrew GPUREG_TEXUNITi_BORDER_COLOR).
    CHECK(t.border_colour[0] == 0.0f && t.border_colour[1] == 0.0f &&
          t.border_colour[2] == 0.0f && t.border_colour[3] == 1.0f);
    // Nearest filters, mirrored S, clamp-to-edge T, one level, an RGB565 texture in FCRAM.
    put(g, pica::texunit_reg(n, 2), 0x00003000);
    put(g, pica::texunit_reg(n, 3), 0);
    put(g, pica::texunit_reg(n, 4), 0x2090EC80 >> 3);
    put(g, pica::texunit_reg(n, 5), pica::kTexRGB565);
    CHECK(pica::texunit_config(g, n, &t) == pica::kNumRegs);
    CHECK(!t.mag_linear && !t.min_linear && !t.mip_linear && t.levels == 1 && t.bias == 0.0f);
    CHECK(t.wrap_s == pica::kWrapMirror && t.wrap_t == pica::kWrapEdge && t.addr == 0x2090EC80);
    CHECK(t.bytes == 128 * 256 * 2);
    // BORDER_COLOR of each unit (0x081, 0x091, 0x099): R in bits 0-7, G 8-15, B 16-23, A 24-31.
    put(g, pica::texunit_reg(n, 0), 0x80C0E0A0u);
    CHECK(pica::texunit_config(g, n, &t) == pica::kNumRegs);
    CHECK(t.border_colour[0] == 0xA0 / 255.0f && t.border_colour[1] == 0xE0 / 255.0f &&
          t.border_colour[2] == 0xC0 / 255.0f && t.border_colour[3] == 0x80 / 255.0f);
    // Wrap 1 is clamp to border, on S and T each by its own field; wrap 0 is clamp to edge.
    const uint32_t border_wraps[4][3] = {
        {0x00001000, pica::kWrapBorder, pica::kWrapEdge},
        {0x00000100, pica::kWrapEdge, pica::kWrapBorder},
        {0x00001100, pica::kWrapBorder, pica::kWrapBorder},
        {0x00000000, pica::kWrapEdge, pica::kWrapEdge}};
    for (const auto& w : border_wraps) {
      put(g, pica::texunit_reg(n, 2), w[0]);
      CHECK(pica::texunit_config(g, n, &t) == pica::kNumRegs);
      CHECK(t.border_colour[0] == 0xA0 / 255.0f && t.border_colour[3] == 0x80 / 255.0f);
      CHECK(t.wrap_s == w[1] && t.wrap_t == w[2]);
    }
    // Wraps 6 and 7 are repeat, S and T each by its own field: 0x00007700 (S = T = 7), then
    // S 6 with T mirrored, S mirrored with T 7.
    const uint32_t wraps[3][3] = {{0x00007700, pica::kWrapRepeat, pica::kWrapRepeat},
                                  {0x00006300, pica::kWrapRepeat, pica::kWrapMirror},
                                  {0x00003700, pica::kWrapMirror, pica::kWrapRepeat}};
    for (const auto& w : wraps) {
      put(g, pica::texunit_reg(n, 2), w[0]);
      CHECK(pica::texunit_config(g, n, &t) == pica::kNumRegs);
      CHECK(t.wrap_s == w[1] && t.wrap_t == w[2]);
    }
  }

  // An A4 setup: unit 0, a 256x256 A4 texture in FCRAM, one level, linear filters, clamp to
  // edge.
  {
    pica::Gpu g;
    setup_unit(g, 0);
    put(g, 0x082, 256u << 16 | 256);
    put(g, 0x083, 0x00000006);
    put(g, 0x084, 0);
    put(g, 0x085, 0x04156150);
    put(g, 0x08E, pica::kTexA4);
    pica::TexUnit t;
    CHECK(pica::texunit_config(g, 0, &t) == pica::kNumRegs);
    CHECK(t.format == pica::kTexA4 && t.addr == 0x20AB0A80 && t.bytes == 256 * 256 / 2);
    CHECK(t.levels == 1 && t.mag_linear && t.min_linear && t.wrap_s == pica::kWrapEdge);
  }

  // An IA4 setup: unit 0, a 256x256 IA4 texture in FCRAM, one level, linear filters, clamp to
  // edge.
  {
    pica::Gpu g;
    setup_unit(g, 0);
    put(g, 0x082, 256u << 16 | 256);
    put(g, 0x083, 0x00000006);
    put(g, 0x084, 0);
    put(g, 0x085, 0x04158310);
    put(g, 0x08E, pica::kTexIA4);
    pica::TexUnit t;
    CHECK(pica::texunit_config(g, 0, &t) == pica::kNumRegs);
    CHECK(t.format == pica::kTexIA4 && t.addr == 0x20AC1880 && t.bytes == 256 * 256);
    CHECK(t.levels == 1 && t.mag_linear && t.min_linear && t.wrap_s == pica::kWrapEdge);
  }

  // The additional formats RGBA5551, HILO8 and I4: two bytes a texel for the first two, half
  // for I4.
  {
    const uint32_t formats[3] = {pica::kTexRGBA5551, pica::kTexHILO8, pica::kTexI4};
    const uint32_t bytes[3] = {64 * 64 * 2, 64 * 64 * 2, 64 * 64 / 2};
    for (uint32_t k = 0; k < 3; ++k) {
      pica::Gpu g;
      setup_unit(g, 0);
      put(g, 0x082, 64u << 16 | 64);
      put(g, 0x083, 0x00000006);
      put(g, 0x084, 0);
      put(g, 0x08E, formats[k]);
      pica::TexUnit t;
      CHECK(pica::texunit_config(g, 0, &t) == pica::kNumRegs);
      CHECK(t.format == formats[k] && t.bytes == bytes[k]);
      // Any bit above the format field, from earlier state as well, stops at the unit's TYPE,
      // also on these formats.
      put(g, 0x08E, 0x10u | formats[k]);
      CHECK(pica::texunit_config(g, 0, &t) == 0x08E);
      put(g, 0x08E, 0x80000000u | formats[k]);
      CHECK(pica::texunit_config(g, 0, &t) == 0x08E);
    }
  }

  // The bias: 13 bits, two's complement, 8 fraction bits.
  {
    const uint32_t lod[] = {0x1E99, 0x1E4C, 0x0080, 0x0FFF, 0x1000};
    const float want[] = {-359 / 256.0f, -436 / 256.0f, 0.5f, 4095 / 256.0f, -16.0f};
    for (uint32_t i = 0; i < 5; ++i) {
      pica::Gpu g;
      setup_unit(g, 0);
      put(g, 0x084, lod[i]);
      pica::TexUnit t;
      CHECK(pica::texunit_config(g, 0, &t) == pica::kNumRegs && t.bias == want[i]);
    }
  }

  // The stops, each on unit 1 (whose registers are its own), in texunit_config()'s order.
  {
    struct Case {
      uint32_t reg, value, stop;
    };
    const Case cases[] = {
        {0x080, 0x00011001, 0x080},  // unit 1 disabled (unit 0 on)
        {0x080, 0x00011402, 0x080},  // texture 3 (procedural) enabled
        {0x080, 0x0001100A, 0x080},  // bit 3, "0x0"
        {0x080, 0x00010002, 0x080},  // bit 12, "0x1", clear
        {0x080, 0x01011002, 0x080},  // bit 24, "0x0" (gbatek: unknown)
        {0x064, 0, 0x064},           // the level of detail off
        {0x096, 14, 0x096},  // a format number beyond gbatek's table
        {0x096, 0x10 | pica::kTexETC1, 0x096},
        {0x092, 128u << 16 | 260, 0x092},   // a height not a multiple of 8
        {0x092, 2048u << 16 | 256, 0x092},  // bit 27, beyond the width
        {0x092, 128u << 16 | 0x0900, 0x092},  // bit 11
        {0x093, 0x01004226, 0x093},  // wrap S 4 still stops (low repeat, high edge in the note)
        {0x093, 0x01002526, 0x093},  // wrap T 5: low side repeat, high side border
        {0x093, 0x01005226, 0x093},  // wrap S 5
        {0x093, 0x01002426, 0x093},  // wrap T 4 still stops
        {0x093, 0x01102226, 0x093},  // bit 20: shadow on unit 0, unknown on 1
        {0x093, 0x11002226, 0x093},  // bit 28: the type (2D is 0)
        {0x093, 0x01002206, 0x093},  // the ETC1 field 0 for an ETC1 texture
        {0x093, 0x01002227, 0x093},  // bit 0
        {0x094, 0x00061F00, 0x094},  // seven levels of a 128x256: the last is 2x4
        {0x094, 0x01001F00, 0x094},  // min level 1 above max level 0
        {0x094, 0x00022F00, 0x094},  // bit 13
        {0x095, 0x1848F600 >> 3 | 0x10000000, 0x095},
    };
    for (const Case& k : cases) {
      pica::Gpu g;
      setup_unit(g, 1);
      put(g, k.reg, k.value);
      if (config(g, 1) != k.stop) printf("register 0x%03X value 0x%08X\n", k.reg, k.value);
      CHECK(config(g, 1) == k.stop);
    }
    // The ETC1 field 2 on another format; texture 2 taking texture 1's coordinates; a bit 16
    // cleared does not matter.
    pica::Gpu g;
    setup_unit(g, 1);
    put(g, 0x096, pica::kTexETC1A4);
    CHECK(config(g, 1) == 0x093);
    setup_unit(g, 2);
    put(g, 0x080, 0x00003004);
    CHECK(config(g, 2) == 0x080);
    put(g, 0x080, 0x00001004);
    CHECK(config(g, 2) == pica::kNumRegs);
  }

  // The coordinates: a map (texcoord0 in o2.xy, 1 in o3.xy, 2 in o4.xy); a map without
  // texcoord1's v.
  {
    pica::Gpu g;
    vt::config(g, 0, 0, 7, kMap);
    pica::VshConfig v;
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    uint8_t uv[2];
    CHECK(pica::texunit_coords(v, 0, uv) && uv[0] == 8 && uv[1] == 9);
    CHECK(pica::texunit_coords(v, 1, uv) && uv[0] == 12 && uv[1] == 13);
    CHECK(pica::texunit_coords(v, 2, uv) && uv[0] == 16 && uv[1] == 17);
    put(g, 0x053, 0x1F1F1F0E);
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    CHECK(!pica::texunit_coords(v, 1, uv) && pica::texunit_coords(v, 0, uv));

    // The GLSL: units 0 and 2 with the colour read (every output declared by the combiner).
    put(g, 0x053, 0x1F1F0F0E);
    put(g, 0x051, 0x0D0C0908);  // colour r, g in o1.xy; texcoord0 in o1.zw
    put(g, 0x052, 0x1F1F1F0A);
    put(g, 0x055, 0x07060B04);  // colour b in o2.x, a in o5.z
    put(g, 0x056, 0x1F141312);
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    pica::Combiner c = {};
    c.sources = 1u << pica::kSrcPrimary | 1u << pica::kSrcTexture0 | 1u << pica::kSrcTexture2;
    char text[1024];
    CHECK(pica::texunit_glsl(c, v, 5, text, sizeof text));
    const char* want =
        "uniform float pica_bias[3];\n"
        "uniform vec4 pica_border[3];\n"
        "uniform int pica_border_axes;\n"
        "uniform sampler2D pica_sampler0;\n"
        "vec4 pica_texture0() {\n"
        "  vec2 pica_uv = vec2(pica_o1.z, pica_o1.w);\n"
        "  if ((pica_border_axes & 1) != 0 && (pica_uv.x < 0.0 || pica_uv.x >= 1.0))\n"
        "    return pica_border[0];\n"
        "  if ((pica_border_axes & 2) != 0 && (pica_uv.y < 0.0 || pica_uv.y >= 1.0))\n"
        "    return pica_border[0];\n"
        "  return texture(pica_sampler0, pica_uv, pica_bias[0]);\n"
        "}\n"
        "uniform sampler2D pica_sampler2;\n"
        "vec4 pica_texture2() {\n"
        "  vec2 pica_uv = vec2(pica_o4.x, pica_o4.y);\n"
        "  if ((pica_border_axes & 16) != 0 && (pica_uv.x < 0.0 || pica_uv.x >= 1.0))\n"
        "    return pica_border[2];\n"
        "  if ((pica_border_axes & 32) != 0 && (pica_uv.y < 0.0 || pica_uv.y >= 1.0))\n"
        "    return pica_border[2];\n"
        "  return texture(pica_sampler2, pica_uv, pica_bias[2]);\n"
        "}\n";
    if (strcmp(text, want) != 0) printf("%s", text);
    CHECK(strcmp(text, want) == 0);
    // Without the colour read; a unit without coordinates; too small.
    c.sources = 1u << pica::kSrcTexture0;
    CHECK(pica::texunit_glsl(c, v, 1, text, sizeof text));
    // combiner_glsl() declares every output, read or not; none is declared here.
    CHECK(strstr(text, "in vec4") == nullptr);
    put(g, 0x052, 0x1F1F1F1F);
    put(g, 0x051, 0x1F1F0908);
    put(g, 0x055, 0x07060504);
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    CHECK(!pica::texunit_glsl(c, v, 1, text, sizeof text));
    put(g, 0x052, 0x1F100D0C);
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    CHECK(pica::texunit_glsl(c, v, 1, text, sizeof text));
    CHECK(!pica::texunit_glsl(c, v, 1, text, 40) && strlen(text) < 40);
    // All three units: the text outgrows the old buffer capacity and fits the shared
    // kTexunitGlslMax; a buffer too small must still fail.
    c.sources = pica::kTextureSources;
    char all[pica::kTexunitGlslMax];
    CHECK(pica::texunit_glsl(c, v, 7, all, sizeof all));
    CHECK(strlen(all) > 1024 && strlen(all) + 1 <= sizeof all);
    CHECK(strstr(all, "uniform sampler2D pica_sampler1;") != nullptr &&
          strstr(all, "return texture(pica_sampler1,") != nullptr);
    CHECK(!pica::texunit_glsl(c, v, 7, text, sizeof text));
  }
  return pass("texunit");
}
