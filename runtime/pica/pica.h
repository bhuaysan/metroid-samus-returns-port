// runtime/pica - the PICA200 command processor. It reads the command lists, stores every
// register write under its byte mask, and ends processing with a named stop at any write it has
// no implementation for. Host code (64-bit); no GL here.
//
// Command format: https://www.3dbrew.org/wiki/GPU/Internal_Registers, "Overview", "Command
// Header" and "Parameter masking".
// Other pages: https://www.3dbrew.org/wiki/GPU/Shader_Instruction_Set (shader instruction
// limits and float24), https://www.3dbrew.org/wiki/Memory_layout (VRAM).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pica {

// Register ids 0x000-0x2FF: the 768 rows of the saved page's register list.
constexpr uint32_t kNumRegs = 0x300;

// Why processing ended. kNone: every list given so far was processed to its end.
enum class Stop : uint8_t {
  kNone,
  kRegister,   // a write to `id` with no implementation: a trigger (pica.cpp), or an id >= kNumRegs
  kTruncated,  // the command starting at word `word` of the list runs past the list's end
  kUnfinalized,  // submit_list(): the list was processed to its end without a FINALIZE write
  kVertexShader,  // a draw's vertex shader program holds what has no implementation (vsh.h)
};

// Not a register: the ids from here on are what a renderer names (Renderer::draw) for a stop in
// the vertex shader's program, made by vsh_stop() (vsh.h); the stop is then kVertexShader.
constexpr uint32_t kVertexShader = 0x10000;

struct Status {
  Stop stop = Stop::kNone;
  uint32_t id = 0;     // kRegister: the register id written; kVertexShader: the vsh_stop() id
  size_t word = 0;     // kTruncated: index of the command's first word in its list
  uint32_t frame = 0;  // the frame of begin_frame() when it stopped
};

// The STOP line for `s`, without a line break, into `buf` (always terminated); returns `buf`.
// kRegister: "pica: STOP DRAWELEMENTS (0x22F) frame 3", the name (GPUREG_ dropped)
// from the saved 3dbrew page, or "pica: STOP 0x045 frame 3" where the page has none and for ids
// >= kNumRegs. kTruncated: "pica: STOP truncated command at word 5
// frame 3". kUnfinalized: "pica: STOP list without FINALIZE frame 3". kVertexShader: "pica: STOP
// vertex shader IFC (0x28) at word 2 frame 3" with the opcode's name from the 3dbrew page ("pica:
// STOP vertex shader 0x10 at word 2 frame 3" where it has none), or "pica: STOP vertex shader
// without END frame 3". kNone: "". The one place the line is made, so that names go in here.
const char* format_stop(const Status& s, char* buf, size_t size);

// The vertex shader's uploaded memory (3dbrew GPU/Internal Registers, "Shader registers"):
// program code and operand descriptors as written through their transfer registers, and the 96
// float uniforms c0-c95. Its configuration (bool and int uniforms, entry point, input and output
// maps, attribute counts) is in the register file, as written. Nothing is decoded.
// Sizes: "there may not be more than 512 instructions and 128 operand descriptors in a shader"
// (3dbrew GPU/Shader Instruction Set); "the 96 float uniform registers (C0..C95)" (gbatek "3DS
// GPU").
constexpr uint32_t kShaderCodeWords = 512, kShaderOpdescs = 128, kFloatUniforms = 96;

// One float uniform as written: each component's bits, float1.8.23 when `f32`, else
// float1.7.16 in bits 0-23 ("Transfer mode (0 = float1.7.16, 1 = float1.8.23)", 3dbrew); the
// word order of both modes is vsh_transfer's (pica.cpp).
struct FloatUniform {
  uint32_t x, y, z, w;
  bool f32;
};

struct ShaderMemory {
  uint32_t code[kShaderCodeWords];
  uint32_t opdesc[kShaderOpdescs];
  FloatUniform f[kFloatUniforms];
};

class Gpu;
// The handler of the vertex shader's transfer registers (pica.cpp).
bool vsh_transfer(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);

// VRAM's physical range, where the colour and depth buffers must lie: "18000000 - 18600000:
// VRAM" (3dbrew "Memory layout").
constexpr uint32_t kVramPhysical = 0x18000000, kVramBytes = 0x00600000;

// The colour and depth buffers as the framebuffer registers describe them (3dbrew
// GPU/Internal Registers, "Framebuffer registers"): physical addresses (COLORBUFFER_LOC,
// DEPTHBUFFER_LOC, "physical address >> 3"), FRAMEBUFFER_DIM's two sizes in the buffer's own axes
// (`width` its bits 0-10, the axis along which a row of 8x8 tiles runs; `height` its bits 12-21
// plus 1), and whether a draw may write each buffer (COLORBUFFER_WRITE, DEPTHBUFFER_WRITE bit 1
// depth, bit 0 stencil).
struct Framebuffer {
  uint32_t colour_addr, depth_addr, width, height;
  bool colour_write, depth_write, stencil_write;
  // STENCIL_TEST (0x105) bit 0: only with it does a draw change stencil values.
  bool stencil_test;
};
// Decodes the registers into `fb`. Returns kNumRegs when they select what runtime/pica
// implements, else the id of the first register that selects anything else, for its STOP line:
// a colour buffer other than RGBA8, a depth buffer other than D24S8, 32x32 blocks, a size not a
// multiple of 8 or a RENDERBUF_DIM unlike FRAMEBUFFER_DIM, a buffer outside VRAM, an enable
// value the page does not list.
uint32_t framebuffer(const Gpu& gpu, Framebuffer* fb);

// The pixel index of (x, y) in a buffer of 8x8 tiles that is `width` pixels wide (x along its
// first axis): tiles one after the other along x, then the next row of tiles; inside a tile the
// bits of x and y interleaved, x first (gbatek "3DS GPU", "3DS Video Texture Swizzling": "the
// interleave occurs on lower three x/y bits only").
constexpr uint32_t tiled_index(uint32_t x, uint32_t y, uint32_t width) {
  return ((y / 8) * (width / 8) + x / 8) * 64 + ((x & 1) | (y & 1) << 1 | (x & 2) << 1 |
                                                 (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3);
}

// A float1.7.16 value in bits 0-23 ("float24": sign bit 23, exponent bits 16-22, mantissa bits
// 0-15) as a float. The exponent is biased by 63, which no page states as a number but the saved
// gbatek "3DS GPU" shows twice: "(float32)*2-40000000h ;convert float1.8.23 to float1.7.24"
// takes 64 from the exponent of a float32 (IEEE single precision, bias 127), and
// "[GPUREG_VIEWPORT_V_SCALE]=0045E000h ;240/2 ;.float24 120.0" is exponent 0x45 = 63 + 6 with
// mantissa 0xE000: 1.875 x 2^6 (3dbrew GPU/Shader Instruction Set: "1.0 can be
// multiplied 63 times by 0.5 until the result compares equal zero"). Exponent 0 is a zero of
// that sign, mantissa dropped; exponent 0x7F an infinity or NaN.
float f24(uint32_t v);

// A draw as the vertex registers describe it (3dbrew GPU/Internal Registers, "Geometry pipeline
// registers"; gbatek "3DS GPU", "Vertex Attribute Arrays"), decoded by draw_config(). Addresses
// are physical. Each of the `attributes` vertex attributes feeds the shader's input register
// `reg` (VSH_ATTRIBUTES_PERMUTATION) either from a vertex array, as `size` components of `type`
// (0 byte, 1 unsigned byte, 2 short, 3 float) at byte `offset` of a vertex of buffer `buffer`,
// or with the fixed value `value`.
struct Attribute {
  bool fixed;
  uint8_t reg, type, size, buffer;
  uint32_t offset;
  float value[4];
};
struct VertexBuffer {
  bool used;
  uint32_t addr, stride;
};
enum class Primitive : uint8_t { kTriangles, kTriangleStrip };
struct Draw {
  Primitive primitive;
  uint32_t index_addr, count;  // `count` 16-bit indices at `index_addr`
  uint32_t attributes;
  Attribute attr[12];
  VertexBuffer buffer[12];
  // FACECULLING_CONFIG as 3dbrew numbers it: 0 none, 1 "Front Face (Counter Clockwise)", 2 "Back
  // Face (Counter Clockwise)"; 3 stops.
  uint8_t cull;
  int32_t viewport_x, viewport_y;
  uint32_t viewport_w, viewport_h;  // along FRAMEBUFFER_DIM's first and second axis
  float depth_scale, depth_offset;  // depth map: scale * z / w + offset, times w in W-buffer mode
  bool w_buffer;                    // DEPTHMAP_MODE: true W-buffer (0), false Z-buffer (1)
  bool depth_test, depth_write, colour_write[4];
  uint8_t depth_func;  // 0 never, 1 always, 2 equal, 3 not equal, 4 less, 5 less or equal, ...
};
// Decodes the registers a DRAWELEMENTS reads into `d`. Returns kNumRegs when they select what
// runtime/pica implements, else the id of the first register that selects anything else, for
// its STOP line.
uint32_t draw_config(const Gpu& gpu, Draw* d);

// What runtime/pica hands to the renderer that holds the colour and depth buffers:
// GPUREG_FRAMEBUFFER_FLUSH and _INVALIDATE, and the draws. Each returns false when it meets
// something it has no implementation for, with `*stop` the register to name. Without a renderer
// these registers stop; a renderer that does not draw stops at DRAWELEMENTS.
class Renderer {
 public:
  virtual bool flush(const Gpu& gpu, uint32_t* stop) = 0;
  virtual bool invalidate(const Gpu& gpu, uint32_t* stop) = 0;
  virtual bool draw(const Gpu&, const Draw&, uint32_t* stop) {
    *stop = 0x22F;
    return false;
  }
  // Player mode: a GPUREG_DRAWELEMENTS write of value 1 with mask 0xF whose draw would stop at
  // `stop` (draw_config()'s register, or what draw() named) asks this first. True: the draw is
  // left out and processing goes on with the next command, the stop not recorded; false (the
  // default): it stops as before. Asked only on that stop path, never for a draw that is drawn.
  // Any other stop is never asked.
  virtual bool left_out(const Gpu&, uint32_t /*stop*/) { return false; }

 protected:
  ~Renderer() = default;
};
bool framebuffer_cache(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
// The handlers of the draw (pica.cpp): the fixed attributes, RESTART_PRIMITIVE, DRAWELEMENTS.
bool fixedattrib_index(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
bool fixedattrib_data(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
bool restart_primitive(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
bool draw_elements(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
// The handler of the fog table's transfer registers, FOG_LUT_INDEX and _DATA0-7 (pica.cpp).
bool fog_lut(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
constexpr uint32_t kFogEntries = 128;  // "Fog Look-Up Table, 128 elements" (3dbrew)
// The handler of the lighting's lookup tables' transfer registers, LIGHTING_LUT_INDEX (0x1C5) and
// _DATA0-7 (0x1C8-0x1CF) (pica.cpp). Tables 0-23, the range LUT_INDEX's table numbers name
// ("0 D0" ... "16-23 DA0-7", 3dbrew), of 256 entries ("a LUT contains 256 entries").
bool lighting_lut(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
constexpr uint32_t kLightTables = 24, kLightEntries = 256;

class Gpu {
 public:
  // The frame number the next STOP line names. Processing state is not changed by it.
  void begin_frame(uint32_t frame) { frame_ = frame; }

  // The renderer that FRAMEBUFFER_FLUSH and _INVALIDATE act on (not owned), or nullptr.
  void set_renderer(Renderer* renderer) { renderer_ = renderer; }

  // Processes one command list of `count` 32-bit words in order. Returns status(): kNone if
  // every command was processed. Once stopped, it stays stopped: later lists, and the rest of
  // this one, are not processed.
  Status submit(const uint32_t* words, size_t count);

  // One command list as submitted with GX ProcessCommandList: submit(), and a list that was
  // processed to its end without a FINALIZE write stops with kUnfinalized ("Failure to write to
  // this register in any command buffer will result in the GPU hanging", 3dbrew GPUREG_FINALIZE).
  Status submit_list(const uint32_t* words, size_t count);

  const Status& status() const { return status_; }

  // The register file: each id's value as merged by its writes (0 before any write), and the
  // bytes any write has ever written (bit i = byte i, as in the header's parameter mask).
  // Ids >= kNumRegs read as 0.
  uint32_t reg(uint32_t id) const { return id < kNumRegs ? regs_[id] : 0; }
  uint32_t written(uint32_t id) const { return id < kNumRegs ? written_[id] : 0; }
  // The whole register file, kNumRegs values as reg() reads them.
  const uint32_t* regs() const { return regs_; }

  // The vertex shader's memory (0 before any write), and the hash a shader cache keys on: 64-bit
  // FNV-1a over the bytes of `code`, then of `opdesc`, as they stand (little-endian words).
  const ShaderMemory& vsh() const { return vsh_; }
  uint64_t vsh_program_hash() const;
  // The float uniforms c0-c95 as the shader reads them (vsh.h, VshConfig::c: a float32
  // uniform's bits, a float24 one through f24()), each decoded when vsh_transfer completes it
  // (0.0 before any write, as f24(0)); vsh_config() copies them on every draw.
  const float (*vsh_floats() const)[4] { return vsh_floats_; }

  // Fixed attribute `i` (0-11) as last written through FIXEDATTRIB_DATA: its float24 X, Y, Z, W;
  // false when it was never written.
  bool fixed_attribute(uint32_t i, uint32_t xyzw[4]) const;

  // The fog table: its kFogEntries 24-bit words as written through FOG_LUT_DATAi
  // (0 before any write), and whether every entry has been written at least once.
  const uint32_t* fog_table() const { return fog_lut_; }
  bool fog_table_complete() const { return fog_written_ == kFogEntries; }

  // Lighting lookup table `n` (< kLightTables): its kLightEntries 24-bit words as written through
  // LIGHTING_LUT_DATAi (0 before any write).
  const uint32_t* lighting_table(uint32_t n) const { return light_lut_[n]; }
  // Changes whenever a lighting table entry does (and at load_state()): while it is the same,
  // so are the tables of this processor and of every copy taken from it since.
  uint32_t lighting_changes() const { return light_changes_; }

  // The processor's part of a savestate: everything above - the register file, the shader memory,
  // the transfer cursors, the fixed attributes, the fog table, the lighting tables, the stop - as
  // this build lays the object out, state_bytes() of them, with the renderer pointer and the count
  // of lighting changes zeroed. The
  // object's own bytes are the state, so a member added later is in the state without a second
  // list to keep; a state is read by the build that wrote it (the size is checked).
  static size_t state_bytes();
  void save_state(uint8_t* out) const;
  // Replaces this processor's state by one save_state() wrote, keeping the renderer. False, and
  // nothing changed, when `size` is not state_bytes() or the bytes hold what no processing of
  // lists leaves: a stop, more partial words of a uniform or a fixed attribute than they have (the
  // other cursors are checked before each use, pica.cpp), a written mask above 0xF, a fog count
  // other than its entries written, a lighting table cursor past its tables.
  bool load_state(const uint8_t* in, size_t size);

 private:
  friend bool vsh_transfer(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool framebuffer_cache(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool fixedattrib_index(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool fixedattrib_data(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool restart_primitive(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool draw_elements(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool fog_lut(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  friend bool lighting_lut(Gpu& gpu, uint32_t id, uint32_t param, uint32_t mask);
  bool write(uint32_t id, uint32_t param, uint32_t mask);
  void stop_at(uint32_t id);

  uint32_t regs_[kNumRegs] = {};
  uint8_t written_[kNumRegs] = {};
  uint32_t frame_ = 0;
  bool finalized_ = false;  // the list being processed has written FINALIZE
  Status status_;
  Renderer* renderer_ = nullptr;
  ShaderMemory vsh_ = {};
  // vsh_program_hash() as last computed, while no code word or descriptor was written since.
  mutable uint64_t vsh_hash_ = 0;
  mutable bool vsh_hashed_ = false;
  // vsh_floats(): vsh_.f decoded, kept in step by vsh_transfer.
  float vsh_floats_[kFloatUniforms][4] = {};
  // The transfer cursors: the next code word, descriptor and float uniform written, the mode of
  // the uniform transfer, and the words of the uniform not yet complete.
  uint32_t code_at_ = 0, opdesc_at_ = 0, float_at_ = 0, pending_n_ = 0;
  bool float32_ = false;
  uint32_t pending_[4] = {};
  // The fixed attributes (float24 X, Y, Z, W), which of them were written, the words of the one
  // being written (3: complete, a new FIXEDATTRIB_INDEX comes first), and whether a
  // RESTART_PRIMITIVE came since the last draw.
  uint32_t fixed_[12][4] = {}, fixed_set_ = 0, fixed_n_ = 3, fixed_words_[3] = {};
  bool restarted_ = false;
  // The fog table, the next entry FOG_LUT_DATAi writes (kFogEntries + 1: no FOG_LUT_INDEX write
  // yet), which entries were ever written and how many.
  uint32_t fog_lut_[kFogEntries] = {}, fog_at_ = kFogEntries + 1, fog_written_ = 0;
  bool fog_set_[kFogEntries] = {};
  // The lighting tables and where LIGHTING_LUT_DATAi writes next: table * kLightEntries + entry,
  // kLightTables * kLightEntries before any LIGHTING_LUT_INDEX write.
  uint32_t light_lut_[kLightTables][kLightEntries] = {};
  uint32_t light_at_ = kLightTables * kLightEntries;
  uint32_t light_changes_ = 0;
};

}  // namespace pica
