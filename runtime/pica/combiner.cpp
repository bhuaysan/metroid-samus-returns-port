// The texture combiner of a draw (combiner.h).
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers, gbatek "3DS GPU" and Khronos
// "glTexEnv" (OpenGL ES 1.1), saved at
// https://registry.khronos.org/OpenGL-Refpages/es1.1/xhtml/glTexEnv.xml.
#include "combiner.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fog.h"
#include "lighting.h"

namespace pica {
namespace {

// GPUREG_TEXENVi_COMBINER's combine values (3dbrew; gbatek "Combine mode values").
enum : uint8_t {
  kReplace = 0,
  kModulate = 1,
  kAdd = 2,
  kAddSigned = 3,
  kInterpolate = 4,
  kSubtract = 5,
  kDot3Rgb = 6,
  kMultiplyAdd = 8,
  kAddMultiply = 9,
};

// How many of the three sources a combine reads: "GL_REPLACE Arg0", "GL_MODULATE Arg0 x Arg1",
// "GL_ADD", "GL_ADD_SIGNED", "GL_SUBTRACT" two, "GL_INTERPOLATE Arg0 x Arg2 + Arg1 x (1 - Arg2)"
// three (Khronos "glTexEnv" (OpenGL ES 1.1)); "Multiply then add" and "Add then multiply" three by
// the ASSUMPTION at combine(); Dot3 RGB (6) the first two. 0: a value without an implementation (7
// Dot3 RGBA; 10-15 unlisted).
constexpr uint8_t kArgs[16] = {1, 2, 2, 2, 3, 2, 2, 0, 3, 3, 0, 0, 0, 0, 0, 0};

// The source values listed (3dbrew "Source values"): 0 primary colour, 1 and 2 the fragment
// primary and secondary colour (lighting), 3-6 textures 0-3, 13 previous buffer, 14 constant,
// 15 previous; 7-12 are not listed.
constexpr uint32_t kListedSources = 0xE07F;
// RGB operands listed: 0-5, 8, 9, 12, 13 ("Source color" ... "One minus source blue").
constexpr uint32_t kListedRgbOps = 0x333F;

// A growing text, for the GLSL source. A host without the memory for it ends the process.
struct Text {
  char* p = nullptr;
  size_t n = 0, cap = 0;
  ~Text() { free(p); }
};

__attribute__((format(printf, 2, 3))) void put(Text& t, const char* format, ...) {
  for (;;) {
    va_list args;
    va_start(args, format);
    const int k = vsnprintf(t.p ? t.p + t.n : nullptr, t.p ? t.cap - t.n : 0, format, args);
    va_end(args);
    if (k < 0) abort();
    if (t.p && t.n + size_t(k) < t.cap) {
      t.n += size_t(k);
      return;
    }
    t.cap = (t.cap + size_t(k) + 1) * 2;
    t.p = static_cast<char*>(realloc(t.p, t.cap));
    if (t.p == nullptr) abort();
  }
}

// The GLSL of lighting_lut_at() for table `uniform`, function `fn`. The table has four entries a
// vec4, each its 24-bit word as a float (exact in highp: below 2^24), decoded here.
void put_lut(Text& t, const char* uniform, const char* fn, bool abs) {
  put(t, "uniform vec4 %s[64];\nfloat %s(float x) {\n", uniform, fn);
  if (abs)
    put(t,
        "  x = max(x, 0.0);\n"
        "  float e = clamp(floor(x * 256.0), 0.0, 255.0);\n"
        "  float f = x * 256.0 - e;\n"
        "  int i = int(e);\n");
  else
    put(t,
        "  float e = clamp(floor(x * 128.0), -128.0, 127.0);\n"
        "  float f = x * 128.0 - e;\n"
        "  int i = int(e) & 255;\n");
  put(t,
      "  float w = %s[i >> 2][i & 3];\n"
      "  float hi = floor(w / 4096.0);\n"
      "  float delta = mod(hi, 2048.0) / 2048.0;\n"
      "  return (w - hi * 4096.0) / 4096.0 + (hi >= 2048.0 ? -delta : delta) * f;\n"
      "}\n",
      uniform);
}

float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

// The operands (3dbrew "RGB operand values", "Alpha operand values"): the component of the
// source each output component takes (0-3 R, G, B, A, the same for all three when `one`), and
// whether it is one minus that.
struct Operand {
  int comp[3];
  bool minus;
};
Operand rgb_operand(uint8_t op) {
  if (op < 2) return {{0, 1, 2}, op == 1};
  const int c = op < 4 ? 3 : op / 4 - 1;  // 2, 3 alpha; 4, 5 red; 8, 9 green; 12, 13 blue
  return {{c, c, c}, (op & 1) != 0};
}
Operand alpha_operand(uint8_t op) {
  const int c = op < 2 ? 3 : op / 2 - 1;  // 0, 1 alpha; 2, 3 red; 4, 5 green; 6, 7 blue
  return {{c, c, c}, (op & 1) != 0};
}

// One combine on one component: GL ES 1.1's table for 0-5. For 8 and 9 the pages give only the
// names "Multiply then add" and "Add then multiply". ASSUMPTION: 8 is Arg0 x Arg1 + Arg2, and 9 is
// min(Arg0 + Arg1, 1) x Arg2, the sum clamped before the product; flips if a 3DS frame shows
// otherwise. Then the scale and the clamp: "The RGB and alpha results of the texture function are
// multiplied by the values of GL_RGB_SCALE and GL_ALPHA_SCALE, respectively, and clamped to the
// range [0, 1]" (glTexEnv).
float combine(uint8_t mode, float a, float b, float c, uint8_t scale) {
  float r = a;
  switch (mode) {
    case kModulate: r = a * b; break;
    case kAdd: r = a + b; break;
    case kAddSigned: r = a + b - 0.5f; break;
    case kInterpolate: r = a * c + b * (1 - c); break;
    case kSubtract: r = a - b; break;
    case kMultiplyAdd: r = a * b + c; break;
    case kAddMultiply: r = (a + b < 1 ? a + b : 1) * c; break;
    default: break;
  }
  return clamp01(r * scale);
}

// Dot3 RGB (6) of the RGB half's arguments a and b, each channel standing for 2c - 1 in [-1, 1]:
// 4 x sum over R, G, B of (a - 0.5)(b - 0.5), clamped to [0, 1], is R, G and B alike; then the RGB
// scale and the clamp as every combine's. ASSUMPTION: the formula is evaluated in float, with no
// 8-bit step inside the combiner, as every other combine here, not with an integer form
// ((2a - 255)(2b - 255) + 128) / 256 per channel, truncated toward zero; the two differ by up to
// one step (FF 80 80 with C0 80 80: 0x81 and 0x80), and the hardware's rounding is unknown; flips
// if a 3DS frame of a Dot3 draw shows the integer form's value or another one.
float dot3(const float a[3], const float b[3]) {
  return clamp01(4 * ((a[0] - 0.5f) * (b[0] - 0.5f) + (a[1] - 0.5f) * (b[1] - 0.5f) +
                      (a[2] - 0.5f) * (b[2] - 0.5f)));
}

// The GLSL of the same combine, over the arguments x0-x2 (vec3 or float).
const char* combine_glsl(uint8_t mode) {
  switch (mode) {
    case kModulate: return "x0 * x1";
    case kAdd: return "x0 + x1";
    case kAddSigned: return "x0 + x1 - 0.5";
    case kInterpolate: return "x0 * x2 + x1 * (1.0 - x2)";
    case kSubtract: return "x0 - x1";
    case kMultiplyAdd: return "x0 * x1 + x2";
    case kAddMultiply: return "min(x0 + x1, 1.0) * x2";
    case kDot3Rgb: return "vec3(clamp(4.0 * dot(x0 - 0.5, x1 - 0.5), 0.0, 1.0))";  // dot3()
    default: return "x0";
  }
}

// Which of sources 1 and 2 (the fragment primary and secondary colour) some stage's combine
// reads, from the SOURCE and COMBINER registers as combiner_config() decodes them (a value it
// stops at may count here; it stops before the lighting's colours matter).
void lit_reads(const Gpu& g, bool reads[2]) {
  for (uint32_t i = 0; i < 6; ++i) {
    const uint32_t b = texenv_reg(i), src = g.reg(b), comb = g.reg(b + 2);
    for (uint32_t h = 0; h < 2; ++h)
      for (uint32_t k = 0; k < kArgs[comb >> (16 * h) & 0xF]; ++k) {
        const uint32_t v = src >> (16 * h + 4 * k) & 0xF;
        if (v == kSrcFragPrimary || v == kSrcFragSecondary) reads[v - kSrcFragPrimary] = true;
      }
  }
}

}  // namespace

// GPUREG_TEXENVi_SOURCE bits 0-11 the RGB sources, 16-27 the alpha sources, 4 bits each;
// _OPERAND bits 0-11 the RGB operands (4 bits each), 12-14, 16-18, 20-22 the alpha operands;
// _COMBINER bits 0-3 RGB, 16-19 alpha; _COLOR R, G, B, A in bits 0-7 ... 24-31; _SCALE bits 0-1
// RGB, 16-17 alpha, "0 1x, 1 2x, 2 4x" (3dbrew; gbatek: "3=?"). What stops: a bit the page does
// not list, a value it does not list, Dot3 RGBA (7) and Dot3 in the alpha half (6 or 7, whose
// meaning there is unknown), scale 3; and, for a source the stage's combine reads, the fragment
// colours of lighting (1, 2; but see below), texture 3 (6) when on, and the previous buffer (13)
// in the first stage.
//
// The previous buffer (13) in stages 1-5. GPUREG_TEXENV_UPDATE_BUFFER (0x0E0) bits 8-11
// "TexEnv 1 ... 4 RGB buffer input", 12-15 the same for alpha, each "0=Previous Buffer,
// 1=Previous"; GPUREG_TEXENV_BUFFER_COLOR (0x0FD) "the texture combiner buffer color", R, G, B, A
// in bits 0-7 ... 24-31 (3dbrew GPU/Internal Registers; gbatek "3DS GPU", the same
// table). "TexEnv i buffer input" says what the buffer holds after stage i, for stage i + 1: the
// buffer stage i reads as source 13 is B(i); B(0) = B(1) = the buffer colour; for i = 1-4,
// B(i+1) is stage i-1's result (Previous as stage i reads it) where the bit of TexEnv i is set,
// else B(i) (the previous buffer). So a stage reads a result two stages back at the least, and
// TexEnv 4's bit feeds stage 5. Per half: the RGB bits move R, G, B, the alpha bits A. Decided by
// one draw of this game (the glow over its finished picture: stage 0 texture 0, stage 1 texture 1
// times a constant, stage 2 RGB Add of Previous and the buffer, bits 8 and 9 set) and Azahar's
// picture of it (unchanged, Old 3DS mode): texture 0 is seen, so stage 2 reads stage 0's result.
// ASSUMPTION: the alpha half follows the RGB half; flips if a 3DS frame shows a draw reading the
// buffer's alpha with a bit of 12-15 set otherwise. ASSUMPTION: the bits of TexEnv 2-4 lag like
// TexEnv 1's measured here; flips if a 3DS frame shows a stage 3-5 reading the buffer otherwise.
// Stage 0 reading 13 stops: 3dbrew also says "Previous buffer (13) always returns zero", which
// the buffer colour, B(0) here, contradicts unless it means the first stage.
//
// Sources 1 and 2 are the fragment lighting's output (GPUREG_LIGHTING_ENABLE0 "0 = disabled";
// GPUREG_LIGHTING_ENABLE1 "set to 1 when fragment lighting is disabled", 3dbrew). With lighting
// off they are Combiner::zeros, (0, 0, 0, 0). A read with the two registers saying neither on nor
// off stops at the first stage that reads source 1 or 2. With lighting on (lighting_on()) a read
// of source 1 or 2 stops at the lighting register lighting_check() names, with its reason
// (Combiner::stop_why), else they are the colours lighting_setup() and lighting_colours() give
// (Combiner::lit).
//
// Source 15 (Previous) in the first stage reads source value 3 (texture 0), in both halves and
// with that half's operand: 3dbrew's "Using Previous (15) as a source in the first TEV stage
// returns the value of source 3" is read as source value 3, and measured in Azahar (unchanged,
// Old 3DS mode, GDB stub): stage 0 alpha Replace of Previous with texture unit 0 on equals
// texture 0's alpha. With unit 0 off it reads (0, 0, 0, 0) like source 3, by the disabled-unit
// assumption above, not measured. ASSUMPTION: the RGB half follows the same rule as the alpha
// half measured here; flips if a 3DS frame with Previous in stage 0's RGB differs from Azahar's.
uint32_t combiner_config(const Gpu& g, Combiner* c) {
  memset(c, 0, sizeof *c);
  // Lighting off is LIGHTING_ENABLE1 (0x1C6) = 1, whatever 0x08F holds; then sources 1 and 2
  // are (0, 0, 0, 0), alpha included. ASSUMPTION: the PICA gives (0, 0, 0, 0) there too; flips
  // if a 3DS frame shows a draw that reads source 1 or 2 with lighting off other than fully
  // transparent. 0x1C6's other bits are on no page: with one of them set the read still stops.
  const bool lighting_off = g.reg(0x1C6) == 1;
  const bool lit = lighting_on(g);
  // Sources 3-5 of a texture unit TEXUNIT_CONFIG (0x080) bits 0-2 disable, source 3 when unit
  // 0's type (0x083 bits 28-30) is 5 (gbatek "Disabled"), and source 6 with bit 10 ("Texture 3
  // enabled") clear are (0, 0, 0, 0), alpha included: the unit is not sampled, its registers do
  // not matter, no border colour, no stale value. ASSUMPTION: the PICA gives (0, 0, 0, 0) for a
  // disabled unit; flips if a 3DS frame shows a draw that reads one otherwise.
  const uint32_t units = g.reg(0x080);
  uint32_t off = 0;  // bit N: source N reads a unit that is off
  for (uint32_t n = 0; n < 3; ++n)
    if (!(units >> n & 1)) off |= 1u << (kSrcTexture0 + n);
  if ((g.reg(0x083) >> 28 & 7) == 5) off |= 1u << kSrcTexture0;
  if (!(units >> 10 & 1)) off |= 1u << 6;
  const uint32_t update = g.reg(0x0E0), buffer = g.reg(0x0FD);
  c->buffer_input[0] = uint8_t(update >> 8 & 0xF);
  c->buffer_input[1] = uint8_t(update >> 12 & 0xF);
  for (uint32_t k = 0; k < 4; ++k) c->buffer_colour[k] = float(buffer >> (8 * k) & 0xFF) / 255.0f;
  for (uint32_t i = 0; i < 6; ++i) {
    const uint32_t b = texenv_reg(i);
    const uint32_t src = g.reg(b), op = g.reg(b + 1), comb = g.reg(b + 2), col = g.reg(b + 3);
    const uint32_t scale = g.reg(b + 4);
    TevStage& s = c->stage[i];
    if ((src & ~0x0FFF0FFFu) != 0) return b;
    if ((op & ~0x00777FFFu) != 0) return b + 1;
    if ((comb & ~0x000F000Fu) != 0) return b + 2;
    if ((scale & ~0x00030003u) != 0) return b + 4;
    for (uint32_t h = 0; h < 2; ++h) {
      s.combine[h] = uint8_t(comb >> (16 * h) & 0xF);
      const uint32_t sc = scale >> (16 * h) & 3;
      if (sc == 3) return b + 4;
      s.scale[h] = uint8_t(1u << sc);
      for (uint32_t k = 0; k < 3; ++k) {
        s.src[h][k] = uint8_t(src >> (16 * h + 4 * k) & 0xF);
        s.op[h][k] = uint8_t(h == 0 ? op >> (4 * k) & 0xF : op >> (12 + 4 * k) & 0x7);
        if (!(kListedSources >> s.src[h][k] & 1)) return b;
        if (h == 0 && !(kListedRgbOps >> s.op[h][k] & 1)) return b + 1;
      }
      if (kArgs[s.combine[h]] == 0 || (h == 1 && s.combine[h] == kDot3Rgb)) return b + 2;
    }
    for (uint32_t h = 0; h < 2; ++h)
      for (uint32_t k = 0; k < kArgs[s.combine[h]]; ++k) {
        uint8_t v = s.src[h][k];
        if (i == 0 && v == kSrcPrevious) v = s.src[h][k] = kSrcTexture0;
        if (off >> v & 1) {
          c->zeros |= 1u << v;
          continue;
        }
        if (v == 6 || (v == kSrcPreviousBuffer && i == 0)) return b;
        if ((v == kSrcFragPrimary || v == kSrcFragSecondary) && lit) {
          if (!c->lit) {
            bool reads[2] = {false, false};  // sources 1, 2 in any stage's combine
            lit_reads(g, reads);
            if (const uint32_t r = lighting_check(g, reads[0], reads[1], &c->stop_why);
                r != kNumRegs)
              return r;
            c->lit = true;
            c->lit_shape = lighting_setup(g, reads[0], reads[1], c->lit_primary, c->lit_light,
                                          c->lit_spec, c->lit_lut, c->lit_fr_lut, c->lit_atten,
                                          c->lit_da_lut);
            // A normal map is read like a stage's texture source: its unit is sampled.
            if (c->lit_shape & kLitBump)
              c->sources |= 1u << (kSrcTexture0 + lit_bump_unit(c->lit_shape));
          }
          c->sources |= 1u << v;
          continue;
        }
        if (v == kSrcFragPrimary || v == kSrcFragSecondary) {
          if (!lighting_off) return b;
          c->zeros |= 1u << v;
          continue;
        }
        c->sources |= 1u << v;
      }
    for (uint32_t k = 0; k < 4; ++k) c->constant[i][k] = float(col >> (8 * k) & 0xFF) / 255.0f;
  }
  return kNumRegs;
}

// The conditions are combiner.h's. GL_MODULATE is "Arg0 x Arg1" and GL_REPLACE "Arg0"
// (Khronos "glTexEnv" (OpenGL ES 1.1)); RGB operand 0 is "Source color" and scale 0
// "1x" (GPUREG_TEXENVi_OPERAND, _SCALE, 3dbrew GPU/Internal Registers).
// ASSUMPTION: the PICA's Modulate of an 8-bit 0 with any value is 0; flips if a 3DS frame shows
// such a product above 0. ASSUMPTION: Replace of Previous with Source color at 1x passes the
// previous RGB on unchanged; flips if a 3DS frame shows it changing.
bool zero_factor(const Combiner& c, uint32_t* stage, uint32_t* other) {
  if (!c.unknown_rgb || c.unknown_alpha) return false;
  auto lit = [](uint8_t v) { return v == kSrcFragPrimary || v == kSrcFragSecondary; };
  uint32_t s = 6;
  for (uint32_t i = 0; i < 6 && s == 6; ++i)
    for (uint32_t h = 0; h < 2; ++h)
      for (uint32_t k = 0; k < kArgs[c.stage[i].combine[h]]; ++k)
        if (lit(c.stage[i].src[h][k])) s = i;
  if (s == 6) return false;
  const TevStage& t = c.stage[s];
  if (t.combine[0] != kModulate || lit(t.src[0][0]) == lit(t.src[0][1])) return false;
  for (uint32_t i = s + 1; i < 6; ++i) {
    const TevStage& u = c.stage[i];
    if (u.combine[0] != kReplace || u.src[0][0] != kSrcPrevious || u.op[0][0] != 0 ||
        u.scale[0] != 1)
      return false;
  }
  if (stage != nullptr) *stage = s;
  if (other != nullptr) *other = lit(t.src[0][0]) ? 1 : 0;
  return true;
}

void combiner_run(const Combiner& c, const float primary[4], const float texel[3][4],
                  float out[4], const float* lit, const float* lit2) {
  static const float kZero[4] = {0, 0, 0, 0};  // Combiner::zeros
  static const float kNoSpecular[4] = {0, 0, 0, 1};  // the secondary colour of no light
  float prim[4], prev[4] = {0, 0, 0, 0}, buf[4];
  for (uint32_t k = 0; k < 4; ++k) prim[k] = clamp01(primary[k]), buf[k] = c.buffer_colour[k];
  for (uint32_t i = 0; i < 6; ++i) {
    const TevStage& s = c.stage[i];
    float next[4];
    for (uint32_t h = 0; h < 2; ++h) {
      float x[3][3] = {};
      for (uint32_t k = 0; k < kArgs[s.combine[h]]; ++k) {
        const uint8_t v = s.src[h][k];
        const float* src = v == kSrcPrimary    ? prim
                           : v == kSrcFragPrimary && c.lit ? (lit ? lit : c.lit_primary)
                           : v == kSrcFragSecondary && c.lit ? (lit2 ? lit2 : kNoSpecular)
                           : c.zeros >> v & 1 ? kZero
                           : v == kSrcConstant ? c.constant[i]
                           : v == kSrcPrevious ? prev
                           : v == kSrcPreviousBuffer ? buf
                                               : texel[v - kSrcTexture0];
        const Operand o = h == 0 ? rgb_operand(s.op[h][k]) : alpha_operand(s.op[h][k]);
        for (uint32_t n = 0; n < 3; ++n)
          x[k][n] = o.minus ? 1 - src[o.comp[n]] : src[o.comp[n]];
      }
      if (h == 0 && s.combine[h] == kDot3Rgb) {
        const float d = dot3(x[0], x[1]);
        for (uint32_t n = 0; n < 3; ++n) next[n] = clamp01(d * float(s.scale[h]));
        continue;
      }
      for (uint32_t n = 0; n < (h == 0 ? 3u : 1u); ++n)
        next[h == 0 ? n : 3] = combine(s.combine[h], x[0][n], x[1][n], x[2][n], s.scale[h]);
    }
    if (i >= 1 && i <= 4) {  // B(i+1), from the Previous this stage read (combiner_config)
      if (c.buffer_input[0] >> (i - 1) & 1) memcpy(buf, prev, 3 * sizeof(float));
      if (c.buffer_input[1] >> (i - 1) & 1) buf[3] = prev[3];
    }
    memcpy(prev, next, sizeof prev);
  }
  memcpy(out, prev, sizeof prev);
}

// Each stage a block: its arguments x0-x2 (vec3 for RGB, then float for alpha) from the sources
// with their operands, the combine, then the scale and clamp into `prev`, which the next stage
// reads as "previous".
uint32_t combiner_glsl(const Combiner& c, const VshConfig& v, const char* textures,
                       char** source, uint8_t alpha_func, uint8_t count, bool w_buffer) {
  static const char kComp[] = "rgba";
  *source = nullptr;
  const bool primary = (c.sources >> kSrcPrimary & 1) != 0;
  if (primary && (v.semantics >> 8 & 0xF) != 0xF) return 0x050;
  const uint32_t shape = c.lit_shape;
  // The lights' terms where the vertex outputs they read reach the fragment (combiner_lit_mapped).
  const bool lights = c.lit && combiner_lit_mapped(c, v);
  const bool fresnel = c.lit && lit_fresnel(shape);
  if (c.lit && !lights && (c.lit_light[1][3] != 0 || lit_needs_quat(shape))) return 0x050;
  const bool second = lights && (shape & kLitSecondary) != 0;
  const bool d0 = second && (shape & kLitD0) != 0;
  Text t;
  put(t,
      "#version 310 es\n"  // a separate program, as vsh_glsl()'s
      "// The PICA200 texture combiner, translated by runtime/pica/combiner.cpp.\n"
      "precision highp float;\n");
  // Every output of the vertex shader is an input here, read or not (texunit_glsl() declares
  // none): the two are separate programs in one pipeline, and Mesa did not validate a pipeline
  // whose fragment program had fewer inputs than the vertex program had outputs.
  for (uint32_t k = 0; k < v.outputs; ++k) put(t, "in vec4 pica_o%u;\n", k);
  if (w_buffer) put(t, "uniform vec2 pica_depth;\n");
  put(t,
      "uniform vec4 pica_const[6];\n%slayout(location = 0) out vec4 pica_colour;\n"
      "layout(location = 1) out vec4 pica_tag;\nuniform float pica_tag_value;\n%s%s%s",
      alpha_func != 1 ? "uniform float pica_alpha_ref;\n" : "",
      count == kCountTagged ? "uniform highp sampler2D pica_tag_map;\n" : "",
      textures ? textures : "",
      c.fog ? fog_glsl(w_buffer) : "");
  // The buffer only where a stage reads it, so that the GLSL of every other draw, and
  // with it the program caches' keys, stays as it was.
  const bool buffer = (c.sources >> kSrcPreviousBuffer & 1) != 0;
  if (buffer) put(t, "uniform vec4 pica_buffer;\n");
  if (c.lit) put(t, "uniform vec4 pica_lit;\n");  // source 1 with lighting on
  if (lights) put(t, "uniform vec4 pica_light[%u];\n", 2 * kMaxLights);
  if (second) put(t, "uniform vec4 pica_spec[%u];\n", 2 * kMaxLights);
  // The D0 and FR tables (lighting_lut_at(), written the same way).
  if (d0) put_lut(t, "pica_lut_d0", "pica_d0", (shape & kLitAbs) != 0);
  if (fresnel) put_lut(t, "pica_lut_fr", "pica_fr", (shape & kLitFrAbs) != 0);
  // Distance attenuation (lighting_colours()), only where a positional light adds a term, so that
  // every other draw's text stays as it was.
  const bool point = lights && (shape & kLitPoint) != 0;
  if (point) {
    put(t, "uniform vec4 pica_atten[%u];\n", 2 * kMaxLights);
    put_lut(t, "pica_lut_da", "pica_da", true);
  }
  put(t, "void main() {\n  vec4 prev = vec4(0.0);\n");
  uint32_t zero_stage = 6, zero_arg = 0;
  if (count == kCountFactorNonZero && zero_factor(c, &zero_stage, &zero_arg))
    put(t, "  bool pica_zero = false;\n");
  else
    zero_stage = 6;
  if (buffer) put(t, "  vec4 buf = pica_buffer;\n");
  if (primary) {
    put(t, "  vec4 pica_primary = clamp(vec4(");
    for (uint32_t k = 0; k < 4; ++k)
      put(t, "%spica_o%u.%c", k ? ", " : "", v.colour[k] / 4, "xyzw"[v.colour[k] % 4]);
    put(t, "), 0.0, 1.0);\n");
  }
  for (uint32_t n = 0; n < 3; ++n)
    if (c.sources >> (kSrcTexture0 + n) & 1)
      put(t, "  vec4 pica_tex%u = pica_texture%u();\n", n, n);
  // Sources 1 and 2 with lighting on: lighting_colours()'s colours, written the same way
  // (lighting.cpp): the quaternion normalized (a zero one left zero), the normal it rotates
  // (0, 0, 1) to, the view vector normalized where read (the raw vector kept for a positional
  // Fresnel light); per light until the one marked unused, its diffuse colour times
  // max(L . N, 0) added to the ambient part, and its specular terms to the secondary colour;
  // the Fresnel FR lookup into source 1's alpha where kLitFresnel and source 2's where
  // kLitFrSecondary; then the clamps.
  if (c.lit) put(t, "  vec4 pica_src1 = pica_lit;\n");
  if (c.lit && (shape & kLitSecondary) != 0)
    put(t, "  vec4 pica_src2 = vec4(0.0, 0.0, 0.0, 1.0);\n");
  if (lights) {
    {
      put(t, "  {\n    vec4 q = vec4(");
      for (uint32_t k = 0; k < 4; ++k)
        put(t, "%spica_o%u.%c", k ? ", " : "", v.normquat[k] / 4, "xyzw"[v.normquat[k] % 4]);
      put(t,
          ");\n"
          "    float ql = dot(q, q);\n"
          "    q *= ql > 0.0 ? inversesqrt(ql) : 0.0;\n"
          "    vec3 n = vec3(2.0 * (q.x * q.z + q.y * q.w), 2.0 * (q.y * q.z - q.x * q.w),\n"
          "                  q.z * q.z + q.w * q.w - q.x * q.x - q.y * q.y);\n");
      if (shape & kLitBump) {  // the normal map's texel rotated instead (lighting_colours())
        put(t, "    vec3 p = 2.0 * pica_tex%u.rgb - 1.0;\n", lit_bump_unit(shape));
        if (shape & kLitRenorm) put(t, "    p.z = sqrt(max(0.0, 1.0 - p.x * p.x - p.y * p.y));\n");
        put(t, "    n = p + 2.0 * cross(q.xyz, cross(q.xyz, p) + q.w * p);\n");
      }
      const bool view = lit_needs_view(shape);
      if (view) {
        put(t, "    vec3 pv = vec3(");
        for (uint32_t k = 0; k < 3; ++k)
          put(t, "%spica_o%u.%c", k ? ", " : "", v.view[k] / 4, "xyzw"[v.view[k] % 4]);
        put(t, ");\n");
        if (shape & kLitPositional) put(t, "    vec3 pv_raw = pv;\n");
        put(t,
            "    float vl = dot(pv, pv);\n"
            "    pv *= vl > 0.0 ? inversesqrt(vl) : 0.0;\n");
      }
      if (fresnel) put(t, "    float pica_fr_value = 1.0;\n");
      {
        put(t,
            "    for (int i = 0; i < %u; ++i) {\n"
            "      if (pica_light[2 * i + 1].w == 0.0) break;\n"
            "      vec3 l = pica_light[2 * i].xyz;\n",
            kMaxLights);
        if (point) put(t, "      float att = 1.0;\n");
        if (point)
          put(t,
              "      if (pica_light[2 * i].w != 0.0) {\n"
              "        l += pv_raw;\n"
              "        float ll = dot(l, l);\n"
              "        if (pica_atten[2 * i].z != 0.0)\n"
              "          att = pica_da(clamp(pica_atten[2 * i].x + pica_atten[2 * i].y * sqrt(ll),\n"
              "                              0.0, 1.0));\n"
              "        l = ll > 0.0 ? l * inversesqrt(ll) : vec3(0.0);\n"
              "      }\n");
        else if (shape & kLitPositional)
          put(t,
              "      if (pica_light[2 * i].w != 0.0) {\n"
              "        l += pv_raw;\n"
              "        float ll = dot(l, l);\n"
              "        l = ll > 0.0 ? l * inversesqrt(ll) : vec3(0.0);\n"
              "      }\n");
        put(t,
            "      float ln = dot(l, n);\n"
            "      float d = max(ln, 0.0);\n");
        put(t, point ? "      pica_src1.rgb += (pica_light[2 * i + 1].rgb * d + "
                       "pica_atten[2 * i + 1].rgb) * att;\n"
                     : "      pica_src1.rgb += pica_light[2 * i + 1].rgb * d;\n");
        const bool geo = second && (shape & kLitGeometric) != 0;
        const uint32_t sel = lit_selector(shape);
        const uint32_t fr_sel = lit_fr_selector(shape);
        const bool fr_h = fresnel && (fr_sel == 0 || fr_sel == 1);
        if (view && (second || fr_h))
          put(t, "      vec3 h = pv + l;\n      float hh = dot(h, h);\n");
        if (second && geo) put(t, "      float g = hh > 0.0 ? min(d / hh, 1.0) : 0.0;\n");
        const bool d0_h = d0 && sel < 2;
        if (d0_h || fr_h)
          put(t, "      vec3 hn = hh > 0.0 ? h * inversesqrt(hh) : vec3(0.0);\n");
        if (second) {
          if (d0) {
            static const char* const kInput[4] = {"dot(n, hn)", "dot(pv, hn)", "dot(n, pv)",
                                                  "ln"};
            put(t, "      float d0 = %.4f * pica_d0(%s);\n", double(lit_scale(shape)),
                kInput[sel & 3]);
          } else {
            put(t, "      float d0 = 1.0;\n");
          }
          if (geo)
            put(t,
                "      vec3 s = d0 * pica_spec[2 * i].rgb * (pica_spec[2 * i].w != 0.0 ? g : 1.0) +\n"
                "          pica_spec[2 * i + 1].rgb * (pica_spec[2 * i + 1].w != 0.0 ? g : 1.0);\n");
          else
            put(t, "      vec3 s = d0 * pica_spec[2 * i].rgb + pica_spec[2 * i + 1].rgb;\n");
          if (shape & kLitClamp) put(t, "      if (d == 0.0) s = vec3(0.0);\n");
          put(t, point ? "      pica_src2.rgb += s * att;\n" : "      pica_src2.rgb += s;\n");
        }
        if (fresnel && fr_sel != 2) {
          const char* const x = fr_sel == 0 ? "dot(n, hn)" : fr_sel == 1 ? "dot(pv, hn)" : "ln";
          put(t, "      pica_fr_value = %.4f * pica_fr(%s);\n", double(lit_fr_scale(shape)), x);
        }
        put(t, "    }\n");
      }
      if (fresnel && lit_fr_selector(shape) == 2)
        put(t, "    pica_fr_value = %.4f * pica_fr(dot(n, pv));\n",
            double(lit_fr_scale(shape)));
      if (shape & kLitFresnel) put(t, "    pica_src1.a = clamp(pica_fr_value, 0.0, 1.0);\n");
      if (shape & kLitFrSecondary)
        put(t, "    pica_src2.a = clamp(pica_fr_value, 0.0, 1.0);\n");
      put(t, "  }\n");
    }
    put(t, "  pica_src1.rgb = min(pica_src1.rgb, vec3(1.0));\n");
    if (second) put(t, "  pica_src2.rgb = clamp(pica_src2.rgb, 0.0, 1.0);\n");
  }
  for (uint32_t i = 0; i < 6; ++i) {
    const TevStage& s = c.stage[i];
    put(t, "  {\n");
    for (uint32_t h = 0; h < 2; ++h) {
      for (uint32_t k = 0; k < kArgs[s.combine[h]]; ++k) {
        const uint8_t src = s.src[h][k];
        char name[24];
        if (src == kSrcPrimary) snprintf(name, sizeof name, "pica_primary");
        else if (src == kSrcFragPrimary && c.lit) snprintf(name, sizeof name, "pica_src1");
        else if (src == kSrcFragSecondary && c.lit) snprintf(name, sizeof name, "pica_src2");
        else if (c.zeros >> src & 1)
          snprintf(name, sizeof name, "vec4(0.0)");  // Combiner::zeros
        else if (src == kSrcConstant) snprintf(name, sizeof name, "pica_const[%u]", i);
        else if (src == kSrcPrevious) snprintf(name, sizeof name, "prev");
        else if (src == kSrcPreviousBuffer) snprintf(name, sizeof name, "buf");
        else snprintf(name, sizeof name, "pica_tex%u", src - kSrcTexture0);
        const Operand o = h == 0 ? rgb_operand(s.op[h][k]) : alpha_operand(s.op[h][k]);
        const char* minus = o.minus ? "1.0 - " : "";
        if (h == 0)
          put(t, "    vec3 x%u = %s%s.%c%c%c;\n", k, minus, name, kComp[o.comp[0]],
              kComp[o.comp[1]], kComp[o.comp[2]]);
        else
          put(t, "    float y%u = %s%s.%c;\n", k, minus, name, kComp[o.comp[0]]);
      }
    }
    // The count's test: the other argument of zero_factor()'s Modulate, operand applied.
    if (i == zero_stage) put(t, "    pica_zero = all(equal(x%u, vec3(0.0)));\n", zero_arg);
    // B(i+1), after this stage's arguments read B(i) (combiner_config).
    if (buffer && i >= 1 && i <= 4) {
      if (c.buffer_input[0] >> (i - 1) & 1) put(t, "    buf.rgb = prev.rgb;\n");
      if (c.buffer_input[1] >> (i - 1) & 1) put(t, "    buf.a = prev.a;\n");
    }
    // The alpha half's arguments are y0-y2: its combine is written over them.
    char alpha[64];
    snprintf(alpha, sizeof alpha, "%s", combine_glsl(s.combine[1]));
    for (char* p = alpha; *p; ++p)
      if (*p == 'x' && p[1] >= '0' && p[1] <= '2') *p = 'y';
    put(t, "    prev = clamp(vec4((%s) * %u.0, (%s) * %u.0), 0.0, 1.0);\n  }\n",
        combine_glsl(s.combine[0]), s.scale[0], alpha, s.scale[1]);
  }
  // The alpha test: the result's alpha as the 8-bit value the colour buffer
  // would hold, on the left of the function, the reference on its right ("0 Never, 1 Always,
  // 2 Equal, 3 Not equal, 4 Less than, 5 Less than or equal, 6 Greater than, 7 Greater than or
  // equal", GPUREG_FRAGOP_ALPHA_TEST); a fragment that fails writes neither colour nor depth.
  static const char* const kAlphaOps[8] = {"", "", "==", "!=", "<", "<=", ">", ">="};
  if (alpha_func == 0)
    put(t, "  discard;\n");
  else if (alpha_func != 1)
    put(t, "  if (!(floor(prev.a * 255.0 + 0.5) %s pica_alpha_ref)) discard;\n",
        kAlphaOps[alpha_func & 7]);
  if (count == kCountTagged)
    put(t, "  if (texelFetch(pica_tag_map, ivec2(gl_FragCoord.xy), 0).r < 0.5) discard;\n");
  if (zero_stage < 6) put(t, "  if (pica_zero) discard;\n");
  // The W-buffer (GPUREG_DEPTHMAP_MODE 0, 3dbrew GPU/Internal Registers): the depth map's result
  // is multiplied by the clip-space w, so depth = (scale * z / w + offset) * w = scale * z +
  // offset * w from the position the shader outputs; z and w are the position components vsh_glsl()
  // writes to pica_o. It is clamped to [0, 1], the depth buffer's range, as the Z-buffer path
  // clamps its depth, and written to gl_FragDepth (Khronos OpenGL ES 3.0 gl_FragDepth and
  // glDepthRangef, both listed in docs/reference/SOURCES.md). With fog the same clamped value is
  // the fog lookup's depth, the depth map's result under W-buffering (fog_glsl()); Z-buffer mode
  // keeps reading gl_FragCoord.z.
  // ASSUMPTION: z and w are interpolated perspective-correctly, like the other varyings; flips if
  // a 3DS frame's depth-tested edges differ from Azahar's pictures.
  if (w_buffer)
    put(t, "  float pica_depth_w = clamp(pica_depth.x * pica_o%u.%c + pica_depth.y * pica_o%u.%c,"
           " 0.0, 1.0);\n"
           "  gl_FragDepth = pica_depth_w;\n",
        v.position[2] / 4, "xyzw"[v.position[2] % 4], v.position[3] / 4,
        "xyzw"[v.position[3] % 4]);
  put(t, "  pica_colour = %s;\n  pica_tag = vec4(pica_tag_value);\n}\n",
      c.fog ? (w_buffer ? "pica_fog(prev, pica_depth_w)" : "pica_fog(prev)") : "prev");
  *source = t.p;
  t.p = nullptr;
  return kNumRegs;
}

// What else a fragment meets after the combiner (3dbrew GPU/Internal Registers), each stopped
// at its register unless it is off or its effect is none:
//   0x0E0 TEXENV_UPDATE_BUFFER bits 0-2 the fog mode: off, or fog (mode 5) as fog_config()
//         decodes it, which names the register to stop at for the rest (gas among them); bits
//         8-15, the buffer inputs, act only through source 13, which combiner_config() decodes;
//   0x100 COLOR_OPERATION bits 0-1 "Fragment operation mode" 0 "Default", bit 8 "Blend mode" 1
//         "Blend", bits 16-25 "0x0E4"; logic ops, gas and shadow modes stop;
//   0x101 BLEND_FUNC, 0x103 BLEND_COLOR, 0x104 FRAGOP_ALPHA_TEST: what fragment_config()
//         takes, checked here in its order;
//   0x105 STENCIL_TEST, 0x047 FRAGOP_CLIP, 0x062 EARLYDEPTH_TEST1,
//         0x118 EARLYDEPTH_TEST2 bit 0 "Enabled (0 = disabled ...)", 0x065 SCISSORTEST_MODE bits
//         0-1 "0 = disabled, 3 = enabled": off.
uint32_t fragment_ops(const Gpu& g) {
  Fog fog;
  if (const uint32_t stop = fog_config(g, &fog); stop != kNumRegs) return stop;
  if (g.reg(0x100) != 0x00E40100) return 0x100;
  Fragment f;
  const uint32_t stop = fragment_config(g, &f);
  if (stop != kNumRegs) return stop;
  if ((g.reg(0x105) & 1) != 0) return 0x105;
  if ((g.reg(0x047) & 1) != 0) return 0x047;
  if ((g.reg(0x062) & 1) != 0) return 0x062;
  if ((g.reg(0x118) & 1) != 0) return 0x118;
  if ((g.reg(0x065) & 3) != 0) return 0x065;
  return kNumRegs;
}

// 3dbrew GPU/Internal Registers, GPUREG_BLEND_FUNC: bits 0-2 the RGB equation, 8-10 the
// alpha equation ("0 Add, 1 Subtract, 2 Reverse subtract, 3 Minimum, 4 Maximum"; "5, 6, 7 appear
// to behave the same as blend equation 0 (Add)", not relied on); 16-19, 20-23 the RGB source and
// destination functions, 24-27, 28-31 the alpha ones ("0 Zero, 1 One, 2 Source color, 3 One
// minus source color, 4 Destination color, 5 One minus destination color, 6 Source alpha,
// 7 One minus source alpha, 8 Destination alpha, 9 One minus destination alpha, 10 Constant
// color, 11 One minus constant color, 12 Constant alpha, 13 One minus constant alpha, 14 Source
// alpha saturate"; gbatek: "Fh = ?"); what the names compute is the equations below.
// GPUREG_BLEND_COLOR bits 0-7 red ... 24-31 alpha. GPUREG_FRAGOP_ALPHA_TEST bit 0 enabled, 4-6
// the function, 8-15 the reference value. GPUREG_COLORBUFFER_READ bits 0-3 "Allow read
// (0 = disable, 0xF = enable)"; gbatek: "Unknown what happens on read disable": a blend that
// reads the colour buffer (a destination function, or a destination factor other than Zero)
// then stops.
//
// The equations 1-4 are GL's of the same names (FUNC_ADD, FUNC_SUBTRACT, FUNC_REVERSE_SUBTRACT,
// MIN and MAX). ASSUMPTION: Subtract is source x factor - destination x
// factor, Reverse subtract the other way round, each clamped to 0 as GL's unsigned normalized
// buffer does; flips if a 3DS frame shows a result that wraps or keeps a sign. Neither page says
// whether Minimum and Maximum apply the factors (GL's MIN and MAX ignore them), so they pass only
// with One and One on their half, where both readings agree; any other pair stops at BLEND_FUNC.
// 5-7 stop: the page's "appear to behave the same as" Add is not relied on.
uint32_t fragment_config(const Gpu& g, Fragment* f) {
  memset(f, 0, sizeof *f);
  const uint32_t blend = g.reg(0x101);
  if ((blend & 0x0000F8F8u) != 0) return 0x101;  // bits the page does not list
  bool reads_dst = false;
  for (uint32_t h = 0; h < 2; ++h) {
    f->eq[h] = uint8_t(blend >> (8 * h) & 7);
    f->src[h] = uint8_t(blend >> (16 + 8 * h) & 0xF);
    f->dst[h] = uint8_t(blend >> (20 + 8 * h) & 0xF);
    if (f->eq[h] >= 5) return 0x101;
    if (f->eq[h] >= 3 && (f->src[h] != 1 || f->dst[h] != 1)) return 0x101;
    for (uint32_t k = 0; k < 2; ++k) {
      const uint8_t fn = k == 0 ? f->src[h] : f->dst[h];
      if (fn >= 14) return 0x101;
      if (fn == 4 || fn == 5 || fn == 8 || fn == 9) reads_dst = true;
    }
    if (f->dst[h] != 0) reads_dst = true;
    if (f->eq[h] != 0 || f->src[h] != 1 || f->dst[h] != 0) f->blend = true;
  }
  if (reads_dst && g.reg(0x112) != 0xF) return 0x112;
  for (uint32_t k = 0; k < 4; ++k) f->colour[k] = float(g.reg(0x103) >> (8 * k) & 0xFF) / 255.0f;
  // FRAGOP_ALPHA_TEST is enable | f << 4 | ref << 8. ASSUMPTION: with bit 0 clear the function
  // and reference fields, bit 7 included, change nothing (the pages: "0 = disabled"); flips if a
  // 3DS frame shows a draw with those fields set and bit 0 clear dropping fragments. With the
  // test on, bit 7 stops because no page lists it.
  const uint32_t alpha = g.reg(0x104);
  if ((alpha & ~((alpha & 1) != 0 ? 0xFF71u : 0xFFF1u)) != 0) return 0x104;
  f->alpha_func = (alpha & 1) != 0 ? uint8_t(alpha >> 4 & 7) : 1;
  f->alpha_ref = uint8_t(alpha >> 8 & 0xFF);
  return kNumRegs;
}

uint32_t lighting_off_shown(const Combiner& c, const Fragment& f) {
  // The blend's colour channels read the source alpha with the function values 6 and 7; what
  // else fragment_ops() lets through reads no alpha but the alpha test.
  const bool reads_alpha = f.blend && ((f.src[0] >= 6 && f.src[0] <= 7) ||
                                       (f.dst[0] >= 6 && f.dst[0] <= 7));
  if (c.unknown_rgb && c.unknown_alpha && f.alpha_func != 1) return c.unknown_reg;
  if (c.unknown_alpha && !c.unknown_rgb && (f.alpha_func != 1 || reads_alpha))
    return c.unknown_reg;
  return kNumRegs;
}

// The quaternion (semantics 0x04-0x07) for any light or Fresnel, and the view vector
// (0x12-0x14) where lit_needs_view() reads it.
bool combiner_lit_mapped(const Combiner& c, const VshConfig& v) {
  if ((v.semantics >> 4 & 0xF) != 0xF) return false;
  return !lit_needs_view(c.lit_shape) || (v.semantics >> 0x12 & 7) == 7;
}

}  // namespace pica
