// The texture units of a draw (texunit.h).
#include "texunit.h"

#include <stdarg.h>
#include <stdio.h>

#include "texture.h"

namespace pica {

// GPUREG_TEXUNIT_CONFIG (0x080): bits 0-2 "Texture 0/1/2 enabled", 3 "0x0", 8-9 "Texture 3
// coordinates", 10 "Texture 3 enabled", 12 "0x1", 13 "Texture 2 coordinates" (0 texture 2,
// 1 texture 1), 16 "Clear texture cache", 17-31 "0x0" (3dbrew; gbatek marks bit 16 "(W)" and
// 24-25 "UNKNOWN"). Bit 16 is not read here: the register file keeps whatever the last write's
// mask let through, and a renderer's texture cache follows memory writes instead. ASSUMPTION: the
// bit acts once, when written, and is no state a later draw depends on; flips if a 3DS frame
// shows a draw that does. Bits 8-9 only matter with texture 3, which stops.
//
// GPUREG_TEXUNIT_LOD_ENABLE (0x064) bit 0: "When disabled, the level of detail is 0 ... and the
// magnification filter is always used"; 0 stops.
//
// GPUREG_TEXUNITi_DIM bits 0-10 height, 16-26 width (11-15 gbatek "UNKNOWN"); _PARAM bits 1
// magnification and 2 minification filter (0 nearest, 1 linear), 4-5 "ETC1 (0 = not ETC1,
// 2 = ETC1) note: still 0 for ETC1A4", 8-10 wrap T, 12-14 wrap S, 16-17 "0x0", 20 shadow (unit 0;
// gbatek: unknown on 1-2), 24 mipmap filter, 28-30 type (unit 0; "0 2D" ... "5 Disabled"), the
// rest gbatek's "UNKNOWN"; _LOD bits 0-12 bias "fixed1.4.8", 16-19 max level, 24-27 min level;
// _ADDR1 bits 0-27 "Texture physical address >> 3"; _TYPE bits 0-3 the format (3dbrew, gbatek).
uint32_t texunit_config(const Gpu& g, uint32_t n, TexUnit* t) {
  const uint32_t config = g.reg(0x080);
  if (!(config >> n & 1) || (config & 0xFFFE0408u) != 0 || !(config >> 12 & 1) ||
      (n == 2 && (config >> 13 & 1)))
    return 0x080;
  if (g.reg(0x064) != 1) return 0x064;
  const uint32_t dim = g.reg(texunit_reg(n, 1)), param = g.reg(texunit_reg(n, 2));
  const uint32_t lod = g.reg(texunit_reg(n, 3)), addr = g.reg(texunit_reg(n, 4));
  const uint32_t type = g.reg(texunit_reg(n, 5));
  t->format = type & 0xF;
  t->width = dim >> 16 & 0x7FF;
  t->height = dim & 0x7FF;
  if ((type & ~0xFu) != 0 || texture_bytes(t->format, 8, 8) == 0) return texunit_reg(n, 5);
  if ((dim & 0xF800F800u) != 0 || texture_bytes(t->format, t->width, t->height) == 0)
    return texunit_reg(n, 1);
  // PARAM: only the filters, the ETC1 field, the wraps and the mipmap filter may be set.
  // The wraps are 3-bit fields; 6 and 7 are repeat on both sides of both axes, S and T each by
  // its own field (the pages list 0-3 only). 4 and 5 stop. ASSUMPTION: 4 and 5 have a repeating
  // low side and a clamping high side (to the edge, to the border colour), with filtering at
  // that edge unknown, and 6 and 7 are repeat; flips if a saved page or a 3DS frame shows
  // otherwise.
  const auto wrap = [](uint32_t w) { return uint8_t(w >= 6 ? uint32_t(kWrapRepeat) : w); };
  t->wrap_t = wrap(param >> 8 & 7);
  t->wrap_s = wrap(param >> 12 & 7);
  const uint32_t border = g.reg(texunit_reg(n, 0));
  for (uint32_t k = 0; k < 4; ++k)
    t->border_colour[k] = float(border >> (8 * k) & 0xFF) / 255.0f;
  const uint32_t etc1 = param >> 4 & 3;
  if ((param & ~0x01007736u) != 0 || (etc1 != (t->format == kTexETC1 ? 2u : 0u)) ||
      t->wrap_s > 3 || t->wrap_t > 3)
    return texunit_reg(n, 2);
  t->mag_linear = param >> 1 & 1;
  t->min_linear = param >> 2 & 1;
  t->mip_linear = param >> 24 & 1;
  // LOD: the bias as a 13-bit two's complement number with 8 fraction bits.
  if ((lod & ~0x0F0F1FFFu) != 0) return texunit_reg(n, 3);
  t->levels = (lod >> 16 & 0xF) + 1;
  t->min_level = lod >> 24 & 0xF;
  t->bias = float(int32_t(lod << 19) >> 19) / 256.0f;
  if (t->min_level >= t->levels) return texunit_reg(n, 3);
  t->bytes = 0;
  for (uint32_t l = 0; l < t->levels; ++l) {
    const size_t b = texture_bytes(t->format, t->width >> l, t->height >> l);
    if (b == 0) return texunit_reg(n, 3);
    t->bytes += uint32_t(b);
  }
  if ((addr & 0xF0000000u) != 0) return texunit_reg(n, 4);
  t->addr = addr << 3;
  return kNumRegs;
}

bool texunit_coords(const VshConfig& v, uint32_t n, uint8_t uv[2]) {
  static const uint8_t kSemantic[3] = {0x0C, 0x0E, 0x16};
  if (n > 2 || (v.semantics >> kSemantic[n] & 3) != 3) return false;
  uv[0] = v.texcoord[n][0];
  uv[1] = v.texcoord[n][1];
  return true;
}

namespace {

// Appends to out[*at, size), keeping it terminated; false once the text does not fit.
__attribute__((format(printf, 4, 5))) bool add(char* out, size_t size, size_t* at,
                                               const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int k = vsnprintf(out + *at, size - *at, format, args);
  va_end(args);
  if (k < 0 || size_t(k) >= size - *at) return false;
  *at += size_t(k);
  return true;
}

}  // namespace

bool texunit_glsl(const Combiner& c, const VshConfig& v, uint32_t units, char* out, size_t size) {
  if (size == 0) return false;
  out[0] = '\0';
  size_t at = 0;
  // The outputs combiner_glsl() declares already: every one of the vertex shader's (a separate
  // program's interface, combiner_glsl()).
  (void)c;
  const uint32_t declared = (1u << v.outputs) - 1;
  if (!add(out, size, &at,
           "uniform float pica_bias[3];\n"
           "uniform vec4 pica_border[3];\n"
           "uniform int pica_border_axes;\n"))
    return false;
  for (uint32_t n = 0; n < 3; ++n) {
    uint8_t uv[2];
    if (!(units >> n & 1)) continue;
    if (!texunit_coords(v, n, uv)) return false;
    for (uint32_t i = 0; i < 2; ++i)
      if (!(declared >> (uv[i] / 4) & 1)) return false;
    if (!add(out, size, &at,
             "uniform sampler2D pica_sampler%u;\n"
             "vec4 pica_texture%u() {\n"
             "  vec2 pica_uv = vec2(pica_o%u.%c, pica_o%u.%c);\n"
             "  if ((pica_border_axes & %d) != 0 && (pica_uv.x < 0.0 || pica_uv.x >= 1.0))\n"
             "    return pica_border[%u];\n"
             "  if ((pica_border_axes & %d) != 0 && (pica_uv.y < 0.0 || pica_uv.y >= 1.0))\n"
             "    return pica_border[%u];\n"
             "  return texture(pica_sampler%u, pica_uv, pica_bias[%u]);\n"
             "}\n",
             n, n, uv[0] / 4, "xyzw"[uv[0] % 4], uv[1] / 4, "xyzw"[uv[1] % 4],
             1u << (2 * n), n, 2u << (2 * n), n, n, n))
      return false;
  }
  return true;
}

}  // namespace pica
