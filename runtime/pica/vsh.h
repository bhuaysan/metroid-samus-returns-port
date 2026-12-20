// The vertex shader of a draw: its configuration decoded, its program translated into GLSL ES
// 3.10 source, and the same program run on the CPU by a reference interpreter, which the tests
// compare the GLSL with. Both take only the instructions runtime/pica implements; any other stops
// by name. No GL here.
//
// Pages: https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set (instruction formats, opcodes,
// operand descriptors, relative addressing, comparison, conditions, control flow, registers) and
// https://www.3dbrew.org/wiki/GPU/Internal_Registers (GPUREG_SH_ENTRYPOINT, _BOOLUNIFORM,
// _OUTMAP_TOTAL, _OUTMAP_Oi, _OUTMAP_MASK).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "pica.h"

namespace pica {

// The output registers the output map names: o0-o6 through SH_OUTMAP_O0-O6.
constexpr uint32_t kShaderOutputs = 7;

// What the program's translation and run depend on besides the shader memory, decoded from the
// registers by vsh_config().
struct VshConfig {
  uint32_t entry;    // VSH_ENTRYPOINT (0x2BA) bits 0-15: the first code word
  uint32_t bools;    // VSH_BOOLUNIFORM (0x2B0) bits 0-15: b0-b15
  uint32_t outputs;  // SH_OUTMAP_TOTAL (0x04F): output k (0 <= k < outputs) is register
  uint8_t out_reg[kShaderOutputs];  // o(out_reg[k]), the k-th set bit of VSH_OUTMAP_MASK
  uint8_t position[4];  // position x, y, z, w: component position[i] % 4 of output position[i] / 4
  uint8_t colour[4];    // the same for the colour's R, G, B, A, where `semantics` holds them
  uint8_t texcoord[3][2];  // the same for texcoord0-2's u and v
  uint8_t normquat[4];  // the same for the quaternion's x, y, z, w (semantics 0x04-0x07)
  uint8_t view[3];      // the same for the view vector's x, y, z (semantics 0x12-0x14)
  uint32_t semantics;   // bit S: an output component carries semantic S (0x00-0x17)
  float c[kFloatUniforms][4];  // c0-c95: a float32 uniform's bits, a float24 one through f24()
  uint8_t ints[4][4];   // i0-i3: X, Y, Z, W bytes (GPUREG_VSH_INTUNIFORM_I0-3); LOOP reads X-Y-Z
};

// Decodes the registers into `v`. Returns kNumRegs when they select what runtime/pica
// implements, else the id of the first register that selects anything else.
uint32_t vsh_config(const Gpu& gpu, VshConfig* v);

// The id a renderer names for a stop in the program (not a register; Gpu::stop_at makes it
// Stop::kVertexShader): the instruction at code word `word` has no implementation, or an operand
// or a placement of it has none (for the translation: its place in the program's flow, vsh.cpp
// block()); word kShaderCodeWords: the program runs past its last code word without an END.
constexpr uint32_t vsh_stop(uint32_t word, uint32_t opcode) {
  return kVertexShader | word << 6 | (opcode & 0x3F);
}
// The opcode's name on the 3dbrew page ("ADD", "MAD", ...), or nullptr for one it lists as "???".
const char* vsh_opcode_name(uint32_t opcode);

// The program from the entry point as GLSL ES 3.10 source, into `*source` (malloc'd, the caller
// frees it; nullptr on a stop): input register vN at attribute location N, output k written to
// `out vec4 pica_o<k>`, the position to gl_Position with the depth map of `uniform vec2
// pica_depth` (scale, offset); the float uniforms as `uniform vec4 c[96]`, the bool uniforms as
// `uniform int pica_b` (bit N for bN). `*inputs` gets the input registers the program reads (bit
// N for vN). Returns kNumRegs, or a vsh_stop() id.
uint32_t vsh_glsl(const Gpu& gpu, const VshConfig& v, char** source, uint32_t* inputs);

// The same program run on one vertex, the page's control flow followed as written: `in` holds
// v0-v15, `out` gets o0-o15 as the program leaves them. Returns kNumRegs, or the vsh_stop() id of
// the instruction it cannot run, which vsh_glsl() stops at too; vsh_glsl() also stops on
// programs whose flow it cannot express as GLSL, which this runs.
uint32_t vsh_run(const Gpu& gpu, const VshConfig& v, const float in[16][4], float out[16][4]);

}  // namespace pica
