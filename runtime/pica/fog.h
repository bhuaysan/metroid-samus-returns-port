// The fog of a draw: fog mode 5 of GPUREG_TEXENV_UPDATE_BUFFER, GPUREG_FOG_COLOR and the
// 128-entry fog table, decoded from the registers, translated into GLSL ES that follows the
// combiner, and run on the CPU by a reference evaluator, which the tests compare the GLSL with.
// No GL here.
//
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers (GPUREG_TEXENV_UPDATE_BUFFER,
// GPUREG_FOG_COLOR, GPUREG_FOG_LINEAR_SLOPE, GPUREG_FOG_LUT_INDEX, GPUREG_FOG_LUT_DATAi and
// "Fog Look-Up Table"), gbatek "3DS GPU" (the same registers). How the table is read from the
// depth is on neither page; see the assumptions in fog.cpp.
#pragma once

#include <stdint.h>

#include "pica.h"

namespace pica {

struct Fog {
  bool on;              // fog mode 5
  bool flip;            // Z flip: the table is read at 1 - depth
  float colour[3];      // GPUREG_FOG_COLOR as R, G, B in 0..1
  float lut[kFogEntries][2];  // each entry's value and its difference from the next, in 0..1 units
};

// Decodes the fog registers into `f`. Returns kNumRegs when they select what runtime/pica
// implements (fog off, or mode 5 with every table entry written), else the register to stop at:
// TEXENV_UPDATE_BUFFER (0x0E0) for another mode (linear fog 1, gas 7, the rest unlisted), the
// shading density source set, or a bit the pages do not list; FOG_COLOR (0x0E1) for bits 24-31
// set; FOG_LUT_DATA0 (0x0E8) when fog is on and some table entry was never written.
uint32_t fog_config(const Gpu& gpu, Fog* f);

// The GLSL ES text of the fog, put before main() of the combiner's fragment shader when
// Combiner::fog is set: `uniform vec4 pica_fog_colour` (R, G, B, and 1.0 for Z flip else 0.0),
// `uniform vec4 pica_fog_lut[64]` (entries 2n and 2n+1 as x, y and z, w: value, difference) and
// `vec4 pica_fog(vec4 colour)`, which reads gl_FragCoord.z (the depth the Z-buffer path writes),
// or with `w_buffer` (GPUREG_DEPTHMAP_MODE 0) `vec4 pica_fog(vec4 colour, float depth)`, whose
// `depth` is the clamped W-buffer depth the combiner computes once for gl_FragDepth as well.
const char* fog_glsl(bool w_buffer = false);

// The same on one fragment: `depth` the depth map's output, `rgba` the combiner's colour, changed
// in place.
void fog_run(const Fog& f, float depth, float rgba[4]);

}  // namespace pica
