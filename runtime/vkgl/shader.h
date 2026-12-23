// GLSL ES 3.10 as the renderer writes it (runtime/pica/vsh.cpp, combiner.cpp, texunit.cpp, fog.cpp,
// lighting.cpp, vshader.cpp instanced_source(), targets.cpp's passes, app/jni/blit.h and app.cpp's
// overlay) to SPIR-V for Vulkan 1.1, and what GL has to know about it. No Vulkan call here, no
// state: every function may run on several threads at once.
//
// The source is rewritten, then compiled by glslang:
//   - the loose uniforms of a stage (not samplers) become one std140 block, set 0 binding 0 for
//     the vertex stage and 1 for the fragment stage; a named uniform block of the vertex stage
//     becomes set 0 binding 2; the samplers become set 1 bindings 0, 1, .. in the order of their
//     first appearance (docs/vulkan.md, the one pipeline layout);
//   - gl_VertexID and gl_InstanceID are gl_VertexIndex and gl_InstanceIndex;
//   - the vertex stage's main() is wrapped: gl_PointSize = 1.0 before it, and after it
//     gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5 unless the specialisation constant
//     kDepthRemapConstant is false.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace vkgl {

enum class Stage : uint8_t { kVertex, kFragment };

// The most samplers one fragment stage may have: the bindings of set 1.
constexpr uint32_t kMaxSamplers = 4;

// The vertex stage's boolean specialisation constant (constant_id) that keeps the depth remap on;
// its default is true.
constexpr uint32_t kDepthRemapConstant = 0;

// A loose uniform that is not a sampler. `type` is GL's (GL_FLOAT, GL_FLOAT_VEC2, GL_INT_VEC4, ..),
// `count` the array's length (1 when it is none), `offset` and `stride` the bytes of element 0 and
// between elements in the stage's std140 block. `array`: declared as an array (GL reports its
// name with "[0]").
struct Uniform {
  std::string name;
  uint32_t type, count, offset, stride;
  bool array;
};
// A sampler uniform: its GL type (GL_SAMPLER_2D, GL_UNSIGNED_INT_SAMPLER_2D, GL_INT_SAMPLER_2D) and
// its binding in set 1.
struct Sampler {
  std::string name;
  uint32_t type, binding;
};
// A named uniform block: the GL binding its layout names, and its size in bytes.
struct Block {
  std::string name;
  uint32_t binding, size;
};
// An attribute of the vertex stage, or a varying of either stage. `type` is GL's.
struct Variable {
  std::string name;
  uint32_t type, location;
};

struct Module {
  Stage stage;
  std::vector<uint32_t> spirv;
  std::string source;  // the GLSL it was compiled from (the pipeline list keeps it)
  std::vector<Uniform> uniforms;
  uint32_t uniform_bytes = 0;  // the size of the stage's block of loose uniforms, 0 when none
  std::vector<Sampler> samplers;
  std::vector<Block> blocks;       // at most one, of the vertex stage
  std::vector<Variable> inputs;    // the vertex stage's attributes; the fragment stage's varyings
  std::vector<Variable> outputs;   // the vertex stage's varyings; the fragment stage's colours
  bool writes_depth = false;       // gl_FragDepth
  bool discards = false;
};

// Compiles `source`. False with the compiler's messages in *log when it does not compile, or when it
// holds something the rewriting above has no rule for (named).
bool compile(Stage stage, const char* source, Module* out, std::string* log);

// The fragment stage's SPIR-V with its varyings' locations set to those of the vertex stage's
// outputs of the same names. False with the reason in *log when a varying the fragment stage
// declares has no output of that name and type.
bool join(const Module& vertex, const Module& fragment, std::vector<uint32_t>* fragment_spirv,
          std::string* log);

// Transform feedback, for the tests that read a vertex stage's results: the SPIR-V of `vertex` with
// the outputs `names` (gl_Position among them) captured interleaved in buffer 0 in this order.
// Its depth remap is off (the captured gl_Position is GL's): for draws that discard the
// rasterisation.
bool capture(const Module& vertex, const char* const* names, uint32_t n,
             std::vector<uint32_t>* spirv, std::string* log);

// A module as bytes and back (program binaries). read() refuses what write() of this version did
// not write, and never reads past `size`; *used is what it took.
void write(const Module& m, std::vector<uint8_t>* out);
bool read(const uint8_t* bytes, size_t size, Module* out, size_t* used);

}  // namespace vkgl
