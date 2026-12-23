// The texture combiner of a draw: its six stages decoded from the registers, translated into a
// GLSL ES 3.10 fragment shader, and run on the CPU by a reference evaluator, which the tests
// compare the GLSL with. Also the fragment operations a draw may pass with what is implemented.
// No GL here.
//
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers (GPUREG_TEXENVi_SOURCE, _OPERAND,
// _COMBINER, _COLOR, _SCALE, GPUREG_TEXENV_UPDATE_BUFFER, the framebuffer registers), gbatek
// "3DS GPU" (the same tables), and for the arithmetic of the combine modes 0-6, which neither page
// gives, Khronos "glTexEnv" (OpenGL ES 1.1),
// https://registry.khronos.org/OpenGL-Refpages/es1.1/xhtml/glTexEnv.xml. No page gives that of
// modes 8 and 9: an ASSUMPTION at combine() in combiner.cpp.
#pragma once

#include <stdint.h>

#include "lighting.h"
#include "pica.h"
#include "vsh.h"

namespace pica {

// The source values of GPUREG_TEXENVi_SOURCE that runtime/pica implements: primary colour,
// textures 0-2, the stage's constant, the previous stage's result; source 15 (Previous) in
// stage 0 reads source 3 (texture 0), both halves with that half's operand, and (0, 0, 0, 0)
// when unit 0 is off (combiner_config); the previous buffer in stages 1-5; and the fragment
// primary and secondary colour (the lighting's output) with lighting on as lighting.h computes
// them (Combiner::lit). Sources 1 and 2 with lighting off, and a texture source (3-6) of a unit
// that is off, read (0, 0, 0, 0) (Combiner::zeros).
enum : uint8_t {
  kSrcPrimary = 0,
  kSrcFragPrimary = 1,
  kSrcFragSecondary = 2,
  kSrcTexture0 = 3,
  kSrcTexture1 = 4,
  kSrcTexture2 = 5,
  kSrcPreviousBuffer = 13,
  kSrcConstant = 14,
  kSrcPrevious = 15,
};
// The bits of Combiner::sources that are a texture unit's.
constexpr uint32_t kTextureSources = 1u << kSrcTexture0 | 1u << kSrcTexture1 | 1u << kSrcTexture2;

// One stage, [0] its RGB half and [1] its alpha half, as combiner_config() decodes them: three
// sources (stage 0's Previous 15 becomes source 3, texture 0), three operands, the combine mode,
// the scale (1, 2 or 4).
struct TevStage {
  uint8_t src[2][3], op[2][3], combine[2], scale[2];
};
struct Combiner {
  TevStage stage[6];
  uint32_t sources;       // bit N: some stage's combine reads source value N (the lighting's
                          // normal map's texture unit counts as read, combiner_config())
  float constant[6][4];   // GPUREG_TEXENVi_COLOR as R, G, B, A in 0..1
  // The combiner buffer (source 13). GPUREG_TEXENV_UPDATE_BUFFER bits 8-11 ([0]) and 12-15
  // ([1]) as bits 0-3: bit k set, the RGB (alpha) buffer stage k+2 reads is the Previous of stage
  // k+1, else the buffer stage k+1 read; GPUREG_TEXENV_BUFFER_COLOR as R, G, B, A in 0..1
  // (combiner_config).
  uint8_t buffer_input[2];
  float buffer_colour[4];
  bool fog;               // the fog follows the stages (fog.h; false here, set by the caller)
  // Bit N: some stage's combine reads source N as (0, 0, 0, 0), alpha included: sources 1 and 2
  // with lighting off, a texture source (3-6) whose unit is off (combiner_config). Such a source
  // is not in `sources`: no unit is sampled for it.
  // ASSUMPTION: sources 1 and 2 with lighting off, and a texture source whose unit is off, read
  // (0, 0, 0, 0); flips if a 3DS frame shows a draw reading one otherwise.
  uint32_t zeros;
  // Compatibility fields for callers that tracked a draw whose lighting was off:
  // combiner_config() always leaves these false and 0.
  bool unknown_alpha, unknown_rgb;
  uint32_t unknown_reg;
  // When combiner_config() stops for a read of source 1 or 2 with lighting on: the reason, put
  // after the register's name in the STOP line by the caller; else nullptr.
  const char* stop_why;
  // Lighting on and source 1 or 2 read (lighting_check() passed): source 1 is the fragment
  // primary colour, `lit_primary` (its ambient part, the same for every fragment, R, G, B, A in
  // 0..1) plus the diffuse terms of the lights in `lit_light`, its alpha the Fresnel value where
  // lit_shape has kLitFresnel; source 2 the secondary colour, the specular terms of the lights in
  // `lit_light` and `lit_spec` with the D0 table `lit_lut`, its alpha the Fresnel value where
  // kLitFrSecondary; for Fresnel the FR table `lit_fr_lut`; what the program computes
  // `lit_shape`; all as lighting_setup() gives them.
  // Uniforms in the GLSL (`uniform vec4 pica_lit`, `pica_light[16]`, `pica_spec[16]`,
  // `pica_lut_d0[64]`, `pica_lut_fr[64]`, and where kLitPoint `pica_atten[16]`, `pica_lut_da[64]`,
  // from `lit_atten` and `lit_da_lut`), inputs of lighting_colours(). Else false and sources 1
  // and 2 read as (0, 0, 0, 0).
  bool lit;
  uint32_t lit_shape;
  float lit_primary[4];
  float lit_light[2 * kMaxLights][4];
  float lit_spec[2 * kMaxLights][4];
  float lit_lut[256];
  float lit_fr_lut[256];
  float lit_atten[2 * kMaxLights][4];
  float lit_da_lut[256];
};

// The first register of stage i's five (SOURCE, OPERAND, COMBINER, COLOR, SCALE follow it).
constexpr uint32_t texenv_reg(uint32_t i) { return i < 4 ? 0x0C0 + 8 * i : 0x0F0 + 8 * (i - 4); }

// Decodes the six stages into `c`. Returns kNumRegs when they select what runtime/pica
// implements, else the register of the first stage that selects anything else.
// A read of source 1 or 2 (the lighting's output) stops at the first stage that reads either,
// unless lighting is off (LIGHTING_ENABLE1 = 1); then they are `zeros`. A read of
// texture 0-2 whose unit TEXUNIT_CONFIG (or unit 0's type 5) switches off, or of texture 3 with
// it off, is `zeros` too; texture 3 on stops.
// With lighting on (lighting.h) a read of source 1 or 2 stops at the register lighting_check()
// names when there is one, its reason in `c->stop_why`, else is let through with c->lit and the
// other lit_* fields set. Source 15 in stage 0 is decoded as source 3 (texture 0), or as
// Combiner::zeros when unit 0 is off; the previous buffer (13) in stage 0 still stops.
uint32_t combiner_config(const Gpu& gpu, Combiner* c);

// The fragment shader of `c` as GLSL ES 3.10 source, into `*source` (malloc'd, the
// caller frees it; nullptr on a stop): every output of `v` declared (`in vec4 pica_o<k>`, as
// vsh_glsl() writes them, k < v.outputs), the primary colour from those that carry the colour
// semantics, the constants as `uniform vec4 pica_const[6]`, source 1 with c.lit from `uniform
// vec4 pica_lit` and, when combiner_lit_mapped(), the diffuse terms of `uniform vec4
// pica_light[16]` (lighting.h, kMaxLights) over the interpolated quaternion; source 2 with c.lit
// the specular terms of the same lights, `uniform vec4 pica_spec[16]` and the D0 table `uniform
// vec4 pica_lut_d0[64]` (where c.lit_shape uses it); source 1's alpha with kLitFresnel and source
// 2's with kLitFrSecondary from `uniform vec4 pica_lut_fr[64]`, the FR table, at its input and
// scale; with kLitPoint each
// positional light's terms scaled by its distance attenuation from `uniform vec4 pica_atten[16]`
// and the table `uniform vec4 pica_lut_da[64]`; the result to `out vec4
// pica_colour`. The text depends on `v`, `c` and c.lit_shape but not on the lights' values:
// those are uniforms.
// A texture source N calls `vec4 pica_texture<N>()`, which `textures` must define (GLSL text put
// before main(); the texture units' GLSL supplies it); nullptr when `c` reads no texture.
// `alpha_func` is the alpha test's function (Fragment::alpha_func): with any but Always (1) the
// result's alpha is compared with `uniform float pica_alpha_ref` and a fragment that fails is
// discarded. With `c.fog` the result goes through fog_glsl()'s pica_fog(): at the clamped
// W-buffer depth with `w_buffer`, else at gl_FragCoord.z.
// The colour is output 0, and output 1 is `out vec4 pica_tag`, every channel `uniform float
// pica_tag_value` (the caller's per-pixel record of an alpha left unknown).
// `count` other than kCountNone makes a program that only counts fragments; after the alpha test
// it discards, with kCountTagged, a fragment at a pixel whose texel of `uniform highp sampler2D
// pica_tag_map` is below 0.5 (the fragments of a draw that would read an alpha left unknown); with
// kCountFactorNonZero, when zero_factor(c) holds, a fragment whose other argument of that Modulate
// is exactly 0.0 in R, G and B (the fragments whose colour could depend on sources 1 and 2; when
// it does not hold, none).
// With `w_buffer` the program writes `gl_FragDepth` from the position outputs that carry z and w
// (`pica_o`, the varyings vsh_glsl() writes) as scale * z + offset * w, the W-buffer depth
// (GPUREG_DEPTHMAP_MODE 0, 3dbrew GPU/Internal Registers), with `uniform vec2 pica_depth` the
// depth scale and offset; the same clamped depth is passed to pica_fog() when c.fog is set.
// Without it the shader text is as it was for the Z-buffer path.
// Returns kNumRegs, or SH_OUTMAP_O0 (0x050) when a stage reads the primary colour and `v` does
// not map all four of its components, or when c.lit_light holds a light or c.lit_shape needs
// Fresnel (lit_needs_quat()) and not combiner_lit_mapped().
enum : uint8_t { kCountNone = 0, kCountTagged = 1, kCountFactorNonZero = 2 };
uint32_t combiner_glsl(const Combiner& c, const VshConfig& v, const char* textures,
                       char** source, uint8_t alpha_func = 1, uint8_t count = kCountNone,
                       bool w_buffer = false);

// Whether the result's colour channels depend on sources 1 and 2 (c.unknown_rgb, its alpha not:
// !c.unknown_alpha) only as one factor of a product: stage s, the first stage that reads source
// 1 or 2 in either half, combines its RGB by Modulate of two arguments, exactly one of them
// source 1 or 2 (any operand); every later stage's RGB is Replace of Previous with the operand
// Source color at scale 1x. Then a fragment whose other argument, after its operand, is 0 in R,
// G and B has the colour 0 whatever sources 1 and 2 are. `*stage` is s and `*other` the other
// argument's index (0 or 1); both may be nullptr.
bool zero_factor(const Combiner& c, uint32_t* stage, uint32_t* other);

// The same stages on one fragment: `primary` the colour as the vertices give it (clamped here
// like the GLSL), `texel[N]` texture N's colour, all in 0..1; where c.lit source 1 `lit` when
// given (the fragment's lighting_colours() primary colour), else c.lit_primary, and source 2
// `lit2` when given (its secondary colour), else (0, 0, 0, 1); the result in `out`.
void combiner_run(const Combiner& c, const float primary[4], const float texel[3][4],
                  float out[4], const float* lit = nullptr, const float* lit2 = nullptr);

// Whether `v` maps the vertex outputs the lighting of `c` reads per fragment: the quaternion's
// four components (needed for the lights or Fresnel), and the view vector's three where
// lit_needs_view(c.lit_shape).
bool combiner_lit_mapped(const Combiner& c, const VshConfig& v);

// The fragment operations and fragment-stage features beyond the combiner: kNumRegs when the
// registers select only what a draw can do now, else the register to stop at.
uint32_t fragment_ops(const Gpu& gpu);

// The blend and the alpha test of a draw, as fragment_config() decodes them from BLEND_FUNC
// (0x101), BLEND_COLOR (0x103) and FRAGOP_ALPHA_TEST (0x104).
struct Fragment {
  bool blend;              // false: equation Add, One and Zero on both halves (the source)
  uint8_t eq[2];           // [0] RGB, [1] alpha: BLEND_FUNC's equation values 0-4
  uint8_t src[2], dst[2];  // [0] RGB, [1] alpha: BLEND_FUNC's function values 0-13
  float colour[4];         // BLEND_COLOR R, G, B, A in 0..1
  uint8_t alpha_func;      // 0 never ... 7 greater or equal; 1 (Always) when the test is off
  uint8_t alpha_ref;       // the reference value, 0-255
};
// kNumRegs and `*f`, or the register to stop at: BLEND_FUNC for an equation 5-7, Minimum (3) or
// Maximum (4) with factors other than One and One on that half, a function value 14 (source
// alpha saturate) or 15, or a bit the page does not list;
// COLORBUFFER_READ (0x112) when a blend reads the colour buffer and that register does not allow
// reading; FRAGOP_ALPHA_TEST for a bit the page does not list. fragment_ops() includes it.
uint32_t fragment_config(const Gpu& gpu, Fragment* f);

// The refusals of a draw with lighting off that depend only on its combiner `c` and its
// Fragment `f`: c.unknown_reg when the result's colour channels and its alpha depend on sources
// 1 and 2 and the alpha test is on (any function but Always, 1), or when only its alpha does and
// either the alpha test is on or the blend's colour channels read the source alpha (function
// values 6, 7: "Source alpha", "One minus source alpha"); else kNumRegs. What else the draw
// refuses for sources 1 and 2 depends on its buffers or its pixels and stays with the caller.
uint32_t lighting_off_shown(const Combiner& c, const Fragment& f);

}  // namespace pica
