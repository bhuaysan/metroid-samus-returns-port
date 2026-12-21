// The texture units 0-2 of a draw: their registers decoded into what a sampler needs, and the
// GLSL ES that defines the combiner's pica_texture<N>() over them. No GL and no memory here: a
// renderer reads the memory and decodes it with texture_decode().
//
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers ("Texturing registers",
// GPUREG_TEXUNIT_LOD_ENABLE), gbatek "3DS GPU" ("Texturing registers (Generic Textures)").
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "combiner.h"
#include "pica.h"
#include "vsh.h"

namespace pica {

// GPUREG_TEXUNITi_PARAM's wrap values that runtime/pica implements ("0 Clamp to edge, 1 Clamp to
// border, 2 Repeat, 3 Mirrored repeat"). texunit_config() gives 6 and 7 as repeat (texunit.cpp).
enum : uint8_t { kWrapEdge = 0, kWrapBorder = 1, kWrapRepeat = 2, kWrapMirror = 3 };

// One texture unit as a draw samples it. The image and its mipmap levels lie one after the other
// from `addr` ("Mipmap data is stored directly following the main texture data"), level l being
// (width >> l) x (height >> l) texels; `bytes` is all of them (texture_bytes() each).
struct TexUnit {
  uint32_t addr, bytes;           // physical; ADDR1 * 8
  uint32_t format, width, height; // TYPE bits 0-3; DIM bits 16-26 width, 0-10 height
  uint32_t levels;                // LOD bits 16-19 (max level) + 1
  uint32_t min_level;             // LOD bits 24-27
  float bias;                     // LOD bits 0-12, fixed1.4.8
  bool mag_linear, min_linear, mip_linear;  // PARAM bits 1, 2, 24
  uint8_t wrap_s, wrap_t;         // PARAM bits 12-14, 8-10
  float border_colour[4];         // BORDER_COLOR (0x081/0x091/0x099) R, G, B, A in 0..1
};

// The registers of unit n: BORDER_COLOR, DIM, PARAM, LOD, ADDR1, TYPE.
constexpr uint32_t texunit_reg(uint32_t n, uint32_t which) {
  return n == 0 ? (which == 5 ? 0x08E : 0x081 + which) : (n == 1 ? 0x091 : 0x099) + which;
}

// Decodes unit n (0-2), which a stage of the draw reads, into `t`. Returns kNumRegs when the
// registers select what runtime/pica implements, else the register to stop at: TEXUNIT_CONFIG
// (0x080) for the unit disabled, texture 3 enabled, texture 2 taking texture 1's coordinates, or
// a bit the pages do not give; TEXUNIT_LOD_ENABLE (0x064) when not 1; the unit's TYPE for a
// format texture_decode() does not take; DIM for a size it refuses; PARAM for wrap 4 or 5,
// a shadow or non-2D type, an ETC1 field that does not match the format, or an unlisted bit;
// LOD for a level smaller than 8x8 or a min level above the max; ADDR1 for bits 28-31.
uint32_t texunit_config(const Gpu& gpu, uint32_t n, TexUnit* t);

// The texture coordinates unit n reads: texcoord n, components (u, v) of the vertex shader's
// outputs as `v` maps them (semantics 0x0C-0x0D, 0x0E-0x0F, 0x16-0x17). False when either is not
// mapped (the draw then stops at SH_OUTMAP_O0).
bool texunit_coords(const VshConfig& v, uint32_t n, uint8_t uv[2]);

// Capacity of a buffer that holds texunit_glsl()'s text for all three units (checked in
// tests/pica/t_texunit.cpp).
constexpr size_t kTexunitGlslMax = 2048;

// GLSL ES text for combiner_glsl()'s `textures`, for the units in `units` (bit n: unit n,
// whose coordinates texunit_coords() found): `uniform sampler2D pica_sampler<n>`, `uniform float
// pica_bias[3]`, `uniform vec4 pica_border[3]`, `uniform int pica_border_axes`
// (bit 2n: unit n's S is clamp to border, bit 2n+1 its T) and `vec4 pica_texture<n>()`, which
// samples with the bias (GL then applies the sampler's filters, wraps and levels, and t = 0 is
// the last row in memory), returning pica_border[n] when a border axis' coordinate is outside
// [0, 1); the outputs it reads are declared by combiner_glsl(), every one of them. Writes at
// most `size` bytes to `out` (always terminated); false when a unit's coordinates are not
// mapped, read an output past v.outputs, or the text does not fit.
bool texunit_glsl(const Combiner& c, const VshConfig& v, uint32_t units, char* out, size_t size);

}  // namespace pica
