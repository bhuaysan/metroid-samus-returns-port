// The fog of a draw (fog.h).
#include "fog.h"

namespace pica {

// GPUREG_TEXENV_UPDATE_BUFFER (0x0E0, 3dbrew and gbatek): bits 0-2 "Fog mode" (0 "Disabled", 1
// "Linear fog", 5 "Fog", 7 "Gas"), bit 3 "Shading density source" (0 "Plain density", 1 "Depth
// density"), bits 8-15 the combiner's buffer inputs (combiner.cpp), bit 16 "Z flip (0 = don't
// flip, 1 = flip)", bits 24-25 "0x0". GPUREG_FOG_COLOR (0x0E1): bits 0-7 red, 8-15 green, 16-23
// blue. A table entry (the "Fog Look-Up Table"): bits 0-12 "fixed1.1.11, Difference from next
// element", bits 13-23 "fixed0.0.11, Value": 11 fraction bits each, the difference signed (two's
// complement, as GPUREG_FOG_LINEAR_SLOPE's "fixed1.4.11 (two's complement)"). ASSUMPTION: the
// value and difference scales and the difference's signed interpretation are the ones below;
// flips if a 3DS frame shows another scale or sign. What stops: any mode but 0 and 5; the
// density source set (a gas setting, on no page for fog); a bit outside these fields, bits 24-25
// not 0; with fog on, FOG_COLOR bits 24-31 and a table with an entry never written (its contents
// before a write are on no page).
uint32_t fog_config(const Gpu& g, Fog* f) {
  const uint32_t mode = g.reg(0x0E0);
  *f = Fog{};
  if ((mode & ~0x0001FF0Fu) != 0) return 0x0E0;
  if ((mode & 7) == 0) return kNumRegs;
  if ((mode & 0xF) != 5) return 0x0E0;
  const uint32_t colour = g.reg(0x0E1);
  if ((colour >> 24) != 0) return 0x0E1;
  if (!g.fog_table_complete()) return 0x0E8;
  f->on = true;
  f->flip = (mode >> 16 & 1) != 0;
  for (uint32_t k = 0; k < 3; ++k) f->colour[k] = float(colour >> (8 * k) & 0xFF) / 255.0f;
  for (uint32_t i = 0; i < kFogEntries; ++i) {
    const uint32_t e = g.fog_table()[i];
    const int32_t diff = int32_t(e & 0x1FFF) - ((e & 0x1000) != 0 ? 0x2000 : 0);
    f->lut[i][0] = float(e >> 13 & 0x7FF) / 2048.0f;
    f->lut[i][1] = float(diff) / 2048.0f;
  }
  return kNumRegs;
}

// The table read at the depth: the 128 entries spread over depth 0..1, the depth clamped to it,
// entry i = floor(depth x 128) (127 at depth 1) and the factor its value plus its difference
// times the fraction past it, clamped to 0..1; with Z flip at 1 - depth ("1 - depth when Z flip
// is set", GPUREG_FOG_LINEAR_SLOPE). The factor weighs the colour against the fog colour as the
// page gives it for linear fog: "RGB = f * color + (1 - f) * GPUREG_FOG_COLOR; alpha is
// unchanged". The depth is gl_FragCoord.z in Z-buffer mode; with `w_buffer` it is the argument,
// the clamped W-buffer depth (3dbrew GPU/Internal Registers: in W-buffer mode the depth map's
// result is multiplied by the clip-space w), which the combiner also writes to gl_FragDepth.
// ASSUMPTION: the table is read this way and the fog mode uses the same mix; flips if a 3DS
// frame shows otherwise.
const char* fog_glsl(bool w_buffer) {
  if (w_buffer)
    return "uniform vec4 pica_fog_colour;\n"
           "uniform vec4 pica_fog_lut[64];\n"
           "vec4 pica_fog(vec4 colour, float depth) {\n"
           "  float d = pica_fog_colour.w != 0.0 ? 1.0 - depth : depth;\n"
           "  float x = clamp(d, 0.0, 1.0) * 128.0;\n"
           "  float i = min(floor(x), 127.0);\n"
           "  vec4 e = pica_fog_lut[int(i) / 2];\n"
           "  vec2 entry = int(i) % 2 == 0 ? e.xy : e.zw;\n"
           "  float f = clamp(entry.x + entry.y * (x - i), 0.0, 1.0);\n"
           "  return vec4(colour.rgb * f + pica_fog_colour.rgb * (1.0 - f), colour.a);\n"
           "}\n";
  return "uniform vec4 pica_fog_colour;\n"
         "uniform vec4 pica_fog_lut[64];\n"
         "vec4 pica_fog(vec4 colour) {\n"
         "  float d = pica_fog_colour.w != 0.0 ? 1.0 - gl_FragCoord.z : gl_FragCoord.z;\n"
         "  float x = clamp(d, 0.0, 1.0) * 128.0;\n"
         "  float i = min(floor(x), 127.0);\n"
         "  vec4 e = pica_fog_lut[int(i) / 2];\n"
         "  vec2 entry = int(i) % 2 == 0 ? e.xy : e.zw;\n"
         "  float f = clamp(entry.x + entry.y * (x - i), 0.0, 1.0);\n"
         "  return vec4(colour.rgb * f + pica_fog_colour.rgb * (1.0 - f), colour.a);\n"
         "}\n";
}

void fog_run(const Fog& f, float depth, float rgba[4]) {
  if (!f.on) return;
  float d = f.flip ? 1.0f - depth : depth;
  d = d < 0 ? 0 : d > 1 ? 1 : d;
  const float x = d * 128.0f;
  uint32_t i = uint32_t(x);
  if (i > kFogEntries - 1) i = kFogEntries - 1;
  float k = f.lut[i][0] + f.lut[i][1] * (x - float(i));
  k = k < 0 ? 0 : k > 1 ? 1 : k;
  for (uint32_t c = 0; c < 3; ++c) rgba[c] = rgba[c] * k + f.colour[c] * (1.0f - k);
}

}  // namespace pica
