// The colour and depth buffers as GL objects (targets.h).
#include "targets.h"

#include <GLES3/gl32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <bit>
#include <memory>
#include <new>

#include "../../shared/fill_record.h"
#include "glcompat.h"
#include "profile.h"

namespace targets {

bool native_screens = false;
bool twice_screens = false;
uint32_t screen_size[2][2] = {{384, 640}, {480, 640}};

namespace {

// A pixel in VRAM and in GL, as 32-bit little-endian words. Colour: "Color components are laid
// out in reverse byte order in memory, with the most significant bits used first"
// (GPUREG_COLORBUFFER_FORMAT, https://www.3dbrew.org/wiki/GPU/Internal_Registers): an RGBA8 pixel
// is the bytes A, B, G, R, and GL's RGBA / UNSIGNED_BYTE is R, G, B, A. Depth: GL's DEPTH_STENCIL
// / UNSIGNED_INT_24_8 word holds depth in bits 8-31 and stencil in 0-7.
// ASSUMPTION: a D24S8 pixel in VRAM holds depth in bits 0-23 and stencil in 24-31; flips if a
// capture shows the depth and stencil fields swapped.
uint32_t to_gl(uint32_t v, bool colour) { return colour ? __builtin_bswap32(v) : v << 8 | v >> 24; }
uint32_t to_vram(uint32_t w, bool colour) { return colour ? __builtin_bswap32(w) : w >> 8 | w << 24; }

// Copies a whole buffer between VRAM at `tiled` (8x8 tiles, pica::tiled_index) and `linear`,
// GL's rows from its first: GL row y (window y) is the buffer's row h - 1 - y in memory, the rows
// counted from the end as a texture's are, so memory row 0 holds the window's top row.
// ASSUMPTION: GL row y is memory row h - 1 - y for colour and depth buffers; flips if a capture
// shows the picture mirrored vertically (a DisplayTransfer that reversed rows would give the same
// screens).
// Only GL's first `rows` rows (memory rows h - rows to h - 1) when `rows` is below h.
void copy(uint8_t* tiled, uint32_t* linear, uint32_t w, uint32_t h, bool colour, bool to_tiled,
          uint32_t rows = ~0u) {
  for (uint32_t y = 0; y < h && y < rows; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      uint8_t* p = tiled + 4 * size_t(pica::tiled_index(x, h - 1 - y, w));
      uint32_t v;
      if (to_tiled) {
        v = to_vram(linear[size_t(y) * w + x], colour);
        memcpy(p, &v, 4);
      } else {
        memcpy(&v, p, 4);
        linear[size_t(y) * w + x] = to_gl(v, colour);
      }
    }
}

bool overlap(uint64_t a, uint64_t a_size, uint64_t b, uint64_t b_size) {
  return a < b + b_size && b < a + a_size;
}

// The depth/stencil read-back. The DEPTH24_STENCIL8 texture is drawn into an RGBA8 texture, one
// fragment per pixel (texelFetch at the fragment's own window position), and that is read: pass 1
// samples depth (a sampler2D with DEPTH_STENCIL_TEXTURE_MODE = DEPTH_COMPONENT, "the depth
// component of the texel in R"), pass 2 stencil (a usampler2D with STENCIL_INDEX), each writing
// its bytes through a colour mask. The mode needs GLES 3.1: the version is checked and every GL
// error fails the read-back by name. The bytes R, G, B, A are then stencil, depth bits 0-7, 8-15,
// 16-23: as a little-endian word, the UNSIGNED_INT_24_8 word (depth in bits 8-31, stencil in
// 0-7) that copy() takes. Depth comes back as a float near n / (2^24 - 1) (a normalized
// fixed-point value), but how near is the sampler's. Two conversions are handled, the "model" of
// the pass: 0, the correctly rounded n / (2^24 - 1), for which round(d x (2^24 - 1)) gives every
// n back; 1, n x fl(1 / (2^24 - 1)), off n once scaled back, for which the shader takes the n
// within 2 of that, nearest first, whose n x fl(1 / (2^24 - 1)) in the shader's float is exactly
// d. Which one a GPU uses is not assumed: before the first depth read-back of a Targets the pass
// is run on a sample of 65,536 values (depth_check()) with model 0, then 1, and the first that
// gives the sample back exactly is kept; with neither the read-back fails by name.
// tests/pica/g_targets checks all 2^24 values on llvmpipe. Each byte b is written as b / 255 into
// a UNORM8 channel, which stores b. A buffer held at a scale (targets.h, Scale) is read at 1x:
// fragment o (a 1x pixel) fetches the texel that holds the 1x pixel's centre,
// floor((o + 0.5) x num / den) = (2o + 1) num / (2 den) in integers, along each axis with its own
// num / den (pack_scale: xn, xd, yn, yd); at 1/1 that is o itself.
const char* const kPackVertex =
    "#version 310 es\n"
    "void main() {\n"
    "  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
const char* const kPackFragment[2] = {
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D pack_depth;\n"
    "uniform int pack_model;\n"
    "uniform ivec4 pack_scale;\n"
    "out vec4 pack_out;\n"
    "void main() {\n"
    "  ivec2 c = 2 * ivec2(gl_FragCoord.xy) + 1;\n"
    "  ivec2 at = ivec2(c.x * pack_scale.x / (2 * pack_scale.y), c.y * pack_scale.z / (2 * pack_scale.w));\n"
    "  float d = texelFetch(pack_depth, at, 0).r;\n"
    "  int n0 = int(round(clamp(d, 0.0, 1.0) * 16777215.0)), n = n0;\n"
    "  bool found = pack_model == 0;\n"
    "  for (int i = 0; i < 5 && !found; ++i) {\n"
    "    int c = clamp(n0 + ((i & 1) == 1 ? (i + 1) / 2 : -(i / 2)), 0, 16777215);\n"
    "    if (float(c) * (1.0 / 16777215.0) == d) { n = c; found = true; }\n"
    "  }\n"
    "  uint u = uint(n);\n"
    "  pack_out = vec4(0.0, float(u & 255u), float(u >> 8 & 255u), float(u >> 16)) / 255.0;\n"
    "}\n",
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp usampler2D pack_stencil;\n"
    "uniform ivec4 pack_scale;\n"
    "out vec4 pack_out;\n"
    "void main() {\n"
    "  ivec2 c = 2 * ivec2(gl_FragCoord.xy) + 1;\n"
    "  ivec2 at = ivec2(c.x * pack_scale.x / (2 * pack_scale.y), c.y * pack_scale.z / (2 * pack_scale.w));\n"
    "  uint s = texelFetch(pack_stencil, at, 0).r;\n"
    "  pack_out = vec4(float(s & 255u) / 255.0, 0.0, 0.0, 0.0);\n"
    "}\n"};

// The DisplayTransfer in GL: one fragment per output pixel, pica::display_transfer()'s arithmetic
// (transfer.cpp) on the colour buffer itself, flushed and not drawn into since. Output pixel x of
// row y (the second axis; out_h may be below in_h) reads input pixel x, or 2x and
// 2x + 1 with the 2x1 downscale, of memory row y, which is GL row gh - 1 - y of the held buffer
// (copy() above): the input's rows lie at the top of the held texture in memory order, also when
// the held buffer is taller than the input.
// Each channel is the byte b the RGBA8 texel holds (texelFetch gives b / 255, round() of it
// times 255 gives b back), the mean of the two rounded down as transfer.cpp takes it, written as
// q / 255 into a UNORM8 channel, which stores q (the pack pass's premise above). GL's R, G, B are
// the input's bytes R, G, B (to_gl()), so the output texel's r, g, b are the output's bytes 2, 1,
// 0 (B, G, R in memory). Output row y is the output texture's GL row y.
// A source held at a scale (targets.h, Scale) runs the same text on its GL pixels
// (transfer_rows the source's GL rows). A halved source twice a screen's width is held at the
// panel's size (targets.h, native_screens): its output is at that size too, transfer_half 0, each
// output texel the source texel of its place (Targets::transfer()).
const char* const kTransferFragment =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D transfer_in;\n"
    "uniform int transfer_half;\n"
    "uniform int transfer_rows;\n"
    "out vec4 transfer_out;\n"
    "void main() {\n"
    "  ivec2 o = ivec2(gl_FragCoord.xy);\n"
    "  ivec2 a = ivec2(transfer_half != 0 ? 2 * o.x : o.x, transfer_rows - 1 - o.y);\n"
    "  uvec3 p = uvec3(round(texelFetch(transfer_in, a, 0).rgb * 255.0));\n"
    "  uvec3 q = transfer_half != 0\n"
    "      ? uvec3(round(texelFetch(transfer_in, a + ivec2(1, 0), 0).rgb * 255.0)) : p;\n"
    "  transfer_out = vec4(vec3((p + q) / 2u) / 255.0, 1.0);\n"
    "}\n";
// The same transfer without the 2x1 downscale: p == q above, so the output byte is the input's
// byte b, and the texel's b / 255 written into a UNORM8 channel stores b (the pack pass's
// premise). One fetch and no arithmetic per fragment; the pass runs once per screen and picture.
const char* const kTransferCopyFragment =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D transfer_in;\n"
    "uniform int transfer_rows;\n"
    "out vec4 transfer_out;\n"
    "void main() {\n"
    "  ivec2 o = ivec2(gl_FragCoord.xy);\n"
    "  transfer_out = vec4(texelFetch(transfer_in, ivec2(o.x, transfer_rows - 1 - o.y), 0).rgb, 1.0);\n"
    "}\n";

// The tiled to tiled RGBA8 to RGBA8 2x2 downscale from held copies: one fragment per output
// pixel, the mean of the four input pixels at (2x, 2y)..(2x + 1, 2y + 1), each channel rounded
// down as pica::display_transfer() computes it (transfer.cpp). The source texture holds the
// transfer's input tiled image, or the part of it from GL pixel transfer_at on (a held copy,
// even along both axes), with GL row y the memory row in_h - 1 - y, as copy() uses; output GL
// row y therefore reads input GL rows 2y and 2y + 1.
// RGBA8 UNORM texels give each byte b as b / 255, round() gives b back, and q / 255 stores q in
// the output's UNORM8 channels (the pack pass's premise above).
const char* const kTransferDown2Fragment =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D transfer_in;\n"
    "uniform ivec2 transfer_at;\n"
    "out vec4 transfer_out;\n"
    "uvec4 byte_at(ivec2 p) {\n"
    "  return uvec4(round(texelFetch(transfer_in, p, 0) * 255.0));\n"
    "}\n"
    "void main() {\n"
    "  ivec2 a = 2 * ivec2(gl_FragCoord.xy) - transfer_at;\n"
    "  uvec4 q = (byte_at(a) + byte_at(a + ivec2(1, 0)) +\n"
    "             byte_at(a + ivec2(0, 1)) + byte_at(a + ivec2(1, 1))) / 4u;\n"
    "  transfer_out = vec4(q) / 255.0;\n"
    "}\n";

// A colour buffer held at a scale, reduced to 1x before it reaches memory: what leaves GL for
// guest memory is first reduced on the GPU, taking the scaled pixel nearest to the 1x pixel's
// centre - the one that holds it, as kPackFragment fetches. The texel's bytes are written back
// unchanged (b / 255 into a UNORM8 channel stores b, the premise above). With down_mirror 1,
// along y, a 1x pixel centre on the border of two texels takes the lower one: a transfer's output
// reads its source's rows in reverse (kTransferFragment), so that is the texel the source's own
// reduction takes (Targets::Output::mirrored).
const char* const kDownFragment =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D down_in;\n"
    "uniform ivec4 down_scale;\n"
    "uniform int down_mirror;\n"
    "out vec4 down_out;\n"
    "void main() {\n"
    "  ivec2 c = 2 * ivec2(gl_FragCoord.xy) + 1;\n"
    "  ivec2 at = ivec2(c.x * down_scale.x / (2 * down_scale.y),\n"
    "                   (c.y * down_scale.z - down_mirror) / (2 * down_scale.w));\n"
    "  down_out = texelFetch(down_in, at, 0);\n"
    "}\n";

// A buffer resampled to another scale (Targets::resample): the 1x pixel `one` a fragment's GL
// pixel holds after a load (upscale()), its rows offset by resample_off to the source buffer's,
// and the source texel that holds that 1x pixel's centre (kPackFragment's and kDownFragment's).
#define RESAMPLE_AT                                                                              \
  "#version 310 es\n"                                                                            \
  "precision highp float;\n"                                                                     \
  "precision highp int;\n"                                                                       \
  "uniform ivec4 resample_from;\n"                                                               \
  "uniform ivec4 resample_to;\n"                                                                 \
  "uniform int resample_off;\n"                                                                  \
  "ivec2 resample_at() {\n"                                                                      \
  "  ivec2 c = 2 * ivec2(gl_FragCoord.xy) + 1;\n"                                                \
  "  ivec2 one = ivec2(c.x * resample_to.y / (2 * resample_to.x),\n"                             \
  "                    c.y * resample_to.w / (2 * resample_to.z) + resample_off);\n"             \
  "  ivec2 d = 2 * one + 1;\n"                                                                   \
  "  return ivec2(d.x * resample_from.x / (2 * resample_from.y),\n"                              \
  "               d.y * resample_from.z / (2 * resample_from.w));\n"                             \
  "}\n"
// Colour: the texel's bytes unchanged. Depth: the 24 bits n the read-back reads (kPackFragment's
// models), written as the float resample_write names. Stencil: one bit a pass, the fragments
// without it discarded.
const char* const kResampleFragment[3] = {
    RESAMPLE_AT
    "uniform highp sampler2D resample_in;\n"
    "out vec4 resample_out;\n"
    "void main() { resample_out = texelFetch(resample_in, resample_at(), 0); }\n",
    RESAMPLE_AT
    "uniform highp sampler2D resample_in;\n"
    "uniform int pack_model;\n"
    "uniform int resample_write;\n"
    "void main() {\n"
    "  float d = texelFetch(resample_in, resample_at(), 0).r;\n"
    "  int n0 = int(round(clamp(d, 0.0, 1.0) * 16777215.0)), n = n0;\n"
    "  bool found = pack_model == 0;\n"
    "  for (int i = 0; i < 5 && !found; ++i) {\n"
    "    int c = clamp(n0 + ((i & 1) == 1 ? (i + 1) / 2 : -(i / 2)), 0, 16777215);\n"
    "    if (float(c) * (1.0 / 16777215.0) == d) { n = c; found = true; }\n"
    "  }\n"
    // 0: n / (2^24 - 1) correctly rounded, made without a division (Mali-G52's is not): n x 2^-24
    // is exact, and the quotient lies between half a float step and one step above it, for every
    // n > 0. 1: n x 2^-24 itself. 2: the shader's division. On the RG DS (Mali-G52, 2026-12-23) 0
    // gives all 2^24 depths back; the division alone changed 24,480 of a sample of 65,536.
    "  uint bits = floatBitsToUint(float(n) * (1.0 / 16777216.0));\n"
    "  if (resample_write == 0 && n > 0) bits += 1u;\n"
    "  if (resample_write == 2) bits = floatBitsToUint(float(n) / 16777215.0);\n"
    "  gl_FragDepth = uintBitsToFloat(bits);\n"
    "}\n",
    RESAMPLE_AT
    "uniform highp usampler2D resample_in;\n"
    "uniform int resample_bit;\n"
    "void main() {\n"
    "  if ((texelFetch(resample_in, resample_at(), 0).r & uint(resample_bit)) == 0u) discard;\n"
    "}\n"};
#undef RESAMPLE_AT

// The load into a buffer held at `s` (up nearest): GL pixel (X, Y) of
// the gw x gh `big` is pixel (floor((X + 0.5) den / num), same for Y) of the w x h `linear`. With
// the read-back's choice (floor((x + 0.5) num / den)) a pixel loaded and read back unchanged is
// the same pixel: for num / den >= 1, (X + 0.5) den / num lies within (x, x + 1) of the pixel x
// whose centre X holds. Each axis with its own num / den; along an axis below 1 (the 4/5 of a
// pair twice a screen's width, targets.h) the load drops 1x pixels and the read-back repeats some:
// not each other's inverse.
void upscale(const uint32_t* linear, uint32_t w, uint32_t* big, uint32_t gw, uint32_t gh, Scale s) {
  for (uint32_t y = 0; y < gh; ++y) {
    const uint32_t* row = linear + size_t((2 * y + 1) * s.yd / (2 * s.yn)) * w;
    for (uint32_t x = 0; x < gw; ++x) big[size_t(y) * gw + x] = row[(2 * x + 1) * s.xd / (2 * s.xn)];
  }
}

GLuint pack_shader(GLenum kind, const char* text) {
  const GLuint s = glCreateShader(kind);
  glShaderSource(s, 1, &text, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    glDeleteShader(s);
    return 0;
  }
  return s;
}

// A program of kPackVertex and `fragment`, or 0 when either does not compile or they do not link.
GLuint pack_program(const char* fragment) {
  const GLuint vs = pack_shader(GL_VERTEX_SHADER, kPackVertex);
  const GLuint fs = pack_shader(GL_FRAGMENT_SHADER, fragment);
  GLuint p = 0;
  GLint linked = 0;
  if (vs != 0 && fs != 0) {
    p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &linked);
  }
  if (vs != 0) glDeleteShader(vs);
  if (fs != 0) glDeleteShader(fs);
  if (p != 0 && !linked) {
    glDeleteProgram(p);
    p = 0;
  }
  return p;
}

// Stencil texturing is GLES 3.1 (DEPTH_STENCIL_TEXTURE_MODE), as are the passes' shaders.
bool gles31() {
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  return major > 3 || (major == 3 && minor >= 1);
}

// The GL state the passes change, put back afterwards: a read-back runs in the middle of a draw's
// setup (pipeline.cpp: a sync() for a texture comes after the vertex arrays, the viewport, the
// depth test and the colour mask are set).
struct Saved {
  GLint program, vao, active, texture, sampler, viewport[4], draw_fbo, read_fbo;
  GLboolean mask[4], caps[6];
};
const GLenum kCaps[6] = {GL_DEPTH_TEST, GL_STENCIL_TEST, GL_BLEND, GL_SCISSOR_TEST, GL_CULL_FACE,
                         GL_DITHER};
constexpr GLenum kPackUnit = 3;  // the pipeline's textures use units 0-2

void save(Saved* s) {
  glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s->vao);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &s->active);
  glActiveTexture(GL_TEXTURE0 + kPackUnit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->texture);
  glGetIntegerv(GL_SAMPLER_BINDING, &s->sampler);
  glGetIntegerv(GL_VIEWPORT, s->viewport);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->draw_fbo);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s->read_fbo);
  glGetBooleanv(GL_COLOR_WRITEMASK, s->mask);
  for (int i = 0; i < 6; ++i) s->caps[i] = glIsEnabled(kCaps[i]);
}

void restore(const Saved& s) {
  glUseProgram(GLuint(s.program));
  glBindVertexArray(GLuint(s.vao));
  glBindTexture(GL_TEXTURE_2D, GLuint(s.texture));
  glBindSampler(kPackUnit, GLuint(s.sampler));
  glActiveTexture(GLenum(s.active));
  glViewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(s.draw_fbo));
  glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(s.read_fbo));
  glColorMask(s.mask[0], s.mask[1], s.mask[2], s.mask[3]);
  for (int i = 0; i < 6; ++i) (s.caps[i] ? glEnable : glDisable)(kCaps[i]);
}

// Puts the state a pass draws with: no test, blend, scissor, cull or dither, an attribute-less
// vertex array, `texture` on unit kPackUnit with no sampler object, NEAREST (texelFetch reads
// level 0 of a complete texture: no mipmaps, so a minification filter without them; an integer
// sampler also needs NEAREST).
void pass_state(GLuint vao, GLuint texture) {
  for (int i = 0; i < 6; ++i) glDisable(kCaps[i]);
  glBindVertexArray(vao);
  glBindSampler(kPackUnit, 0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

// (Re)allocates the RGBA8 `texture` at w x h and attaches it to `fbo`.
void colour_target(GLuint texture, GLuint fbo, uint32_t w, uint32_t h) {
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLsizei(w), GLsizei(h), 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
}

}  // namespace

// The memory of `size` bytes at physical `addr` in what the targets were given, or nullptr.
uint8_t* Targets::memory(uint32_t addr, uint32_t size) const {
  if (vram_ != nullptr && addr >= pica::kVramPhysical &&
      uint64_t(addr) - pica::kVramPhysical + size <= pica::kVramBytes)
    return vram_ + (addr - pica::kVramPhysical);
  if (fcram_ != nullptr && addr >= kFcramPhysical && uint64_t(addr) - kFcramPhysical + size <= kFcramBytes)
    return fcram_ + (addr - kFcramPhysical);
  return nullptr;
}

bool Targets::passes() {
  if (pack_vao_ != 0) return true;
  if (!gles31()) {
    gl_failure_ = "the depth/stencil read-back and the transfer need GLES 3.1 (stencil texturing)";
    return false;
  }
  pack_program_[0] = pack_program(kPackFragment[0]);
  pack_program_[1] = pack_program(kPackFragment[1]);
  transfer_program_ = pack_program(kTransferFragment);
  transfer_copy_program_ = pack_program(kTransferCopyFragment);
  transfer_down2_program_ = pack_program(kTransferDown2Fragment);
  down_program_ = pack_program(kDownFragment);
  for (int i = 0; i < 3; ++i) resample_program_[i] = pack_program(kResampleFragment[i]);
  if (pack_program_[0] == 0 || pack_program_[1] == 0 || transfer_program_ == 0 ||
      transfer_copy_program_ == 0 || transfer_down2_program_ == 0 || down_program_ == 0 ||
      resample_program_[0] == 0 || resample_program_[1] == 0 || resample_program_[2] == 0) {
    gl_failure_ = "the depth/stencil read-back's or the transfer's shaders do not compile or link";
    return false;
  }
  glGenVertexArrays(1, &pack_vao_);
  glGenTextures(kPacks, pack_texture_);
  glGenFramebuffers(kPacks, pack_fbo_);
  return true;
}

// Reads the DEPTH24_STENCIL8 `texture` (w x h) into `linear` (w x h words, GL's rows from its
// first, as glReadPixels gives them) through the pass described above. The pass's RGBA8 target is
// one of kPacks kept at their sizes, so that buffers of different sizes that alternate do not
// reallocate it each time.
int Targets::pack_target(uint32_t w, uint32_t h) {
  int k = 0;
  while (k < kPacks && !(pack_width_[k] == w && pack_height_[k] == h)) ++k;
  if (k == kPacks) {
    k = int(pack_next_++ % kPacks);
    colour_target(pack_texture_[k], pack_fbo_[k], w, h);
    pack_width_[k] = w, pack_height_[k] = h;
  }
  return k;
}

bool Targets::read_colour(uint32_t texture, uint32_t w, uint32_t h, Scale scale, uint32_t* linear,
                          uint32_t into, bool mirrored) {
  if (!passes()) return false;
  Saved saved;
  save(&saved);  // leaves unit kPackUnit active
  const int k = into != 0 ? 0 : pack_target(w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, into != 0 ? into : pack_fbo_[k]);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glViewport(0, 0, GLsizei(w), GLsizei(h));
  pass_state(pack_vao_, texture);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glUseProgram(down_program_);
  glUniform1i(glGetUniformLocation(down_program_, "down_in"), GLint(kPackUnit));
  glUniform4i(glGetUniformLocation(down_program_, "down_scale"), GLint(scale.xn), GLint(scale.xd),
              GLint(scale.yn), GLint(scale.yd));
  glUniform1i(glGetUniformLocation(down_program_, "down_mirror"), mirrored ? 1 : 0);
  if (ok) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (ok && into == 0) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, pack_fbo_[k]);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, linear);
  }
  ok = gl_ok() && ok;
  restore(saved);
  ++restores_;  // state_restores()
  if (!ok) gl_failure_ = "the reduction of a scaled colour buffer to 1x failed in GL";
  return ok;
}

bool Targets::read_depth_stencil(uint32_t texture, uint32_t w, uint32_t h, Scale scale,
                                 uint32_t* linear) {
  if (!passes()) return false;
  Saved saved;
  save(&saved);  // leaves unit kPackUnit active
  const int k = pack_target(w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, pack_fbo_[k]);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glViewport(0, 0, GLsizei(w), GLsizei(h));
  pass_state(pack_vao_, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
  const GLenum mode[2] = {GL_DEPTH_COMPONENT, GL_STENCIL_INDEX};
  const char* const sampler[2] = {"pack_depth", "pack_stencil"};
  for (int i = 0; ok && i < 2; ++i) {
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GLint(mode[i]));
    glUseProgram(pack_program_[i]);
    glUniform1i(glGetUniformLocation(pack_program_[i], sampler[i]), GLint(kPackUnit));
    if (i == 0) glUniform1i(glGetUniformLocation(pack_program_[0], "pack_model"), depth_model_);
    glUniform4i(glGetUniformLocation(pack_program_[i], "pack_scale"), GLint(scale.xn),
                GLint(scale.xd), GLint(scale.yn), GLint(scale.yd));
    if (i == 0) glColorMask(GL_FALSE, GL_TRUE, GL_TRUE, GL_TRUE);
    else glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT);
  if (ok) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, pack_fbo_[k]);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, linear);
  }
  ok = gl_ok() && ok;
  restore(saved);
  ++restores_;  // state_restores()
  if (!ok) gl_failure_ = "the depth/stencil read-back's pass failed in GL";
  return ok;
}

bool Targets::depth_model() {
  if (depth_model_ >= 0) return true;
  static char line[2][200];
  for (int m = 0; m < 2; ++m) {
    depth_model_ = m;
    if (check(0, 65536, 257)) return true;
    snprintf(line[m], sizeof line[m], "%.190s", gl_failure_ != nullptr ? gl_failure_ : "?");
  }
  depth_model_ = -1;
  snprintf(check_line_, sizeof check_line_, "no depth conversion fits this GPU: %.200s / %.200s",
           line[0], line[1]);
  gl_failure_ = check_line_;
  return false;
}

bool Targets::depth_check(uint32_t first, uint32_t count, uint32_t step) {
  held();  // the pipeline's held draw first (before_gl)
  gl_failure_ = nullptr;
  return depth_model() && check(first, count, step);
}

bool Targets::check(uint32_t first, uint32_t count, uint32_t step) {
  gl_failure_ = nullptr;
  const uint32_t w = count < 1024 ? count : 1024, h = count == 0 ? 0 : (count + w - 1) / w;
  uint32_t* words = static_cast<uint32_t*>(malloc(size_t(w) * h * 4 + 4));
  uint32_t* back = static_cast<uint32_t*>(malloc(size_t(w) * h * 4 + 4));
  if (count == 0 || words == nullptr || back == nullptr) {
    free(words);
    free(back);
    gl_failure_ = "no memory for the depth read-back's check";
    return false;
  }
  // Value i: depth first + i * step (mod 2^24), stencil 255 minus its low byte; the rest of the
  // last row repeats value 0.
  for (uint32_t i = 0; i < w * h; ++i) {
    const uint32_t n = (first + (i < count ? i : 0) * step) & 0xFFFFFF;
    words[i] = n << 8 | (255 - (n & 0xFF));
  }
  GLuint texture = 0;
  GLint before = 0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &before);
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, GLsizei(w), GLsizei(h), 0, GL_DEPTH_STENCIL,
               GL_UNSIGNED_INT_24_8, words);
  glBindTexture(GL_TEXTURE_2D, GLuint(before));
  bool ok = gl_ok() && read_depth_stencil(texture, w, h, Scale(), back);
  glDeleteTextures(1, &texture);
  uint32_t changed = 0, first_changed = 0;
  for (uint32_t i = 0; ok && i < count; ++i)
    if (back[i] != words[i] && changed++ == 0) first_changed = i;
  if (changed != 0) {
    const uint32_t i = first_changed;
    snprintf(check_line_, sizeof check_line_,
             "the depth/stencil read-back is not exact on this GPU: %u of %u values came back "
             "changed, the first depth 0x%06X stencil 0x%02X as 0x%06X 0x%02X",
             changed, count, words[i] >> 8, words[i] & 0xFF, back[i] >> 8, back[i] & 0xFF);
    gl_failure_ = check_line_;
    ok = false;
  }
  if (!ok && gl_failure_ == nullptr) gl_failure_ = "the depth read-back's check failed in GL";
  free(words);
  free(back);
  return ok;
}

bool Targets::resample_pass(bool depth, uint32_t from, Scale fs, uint32_t to, uint32_t to_w,
                            uint32_t to_h, Scale ts, int off, uint32_t y, uint32_t rows,
                            int stencil) {
  if (!passes()) return false;
  if (read_fbo_ == 0) glGenFramebuffers(1, &read_fbo_);
  Saved saved;
  save(&saved);  // leaves unit kPackUnit active
  GLboolean depth_mask = GL_TRUE;
  GLint stencil_mask = 0xFF, depth_func = GL_LESS;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
  glGetIntegerv(GL_STENCIL_WRITEMASK, &stencil_mask);
  glGetIntegerv(GL_DEPTH_FUNC, &depth_func);
  glBindFramebuffer(GL_FRAMEBUFFER, read_fbo_);
  if (depth) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, depth ? GL_DEPTH_STENCIL_ATTACHMENT : GL_COLOR_ATTACHMENT0,
                         GL_TEXTURE_2D, to, 0);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glViewport(0, 0, GLsizei(to_w), GLsizei(to_h));
  pass_state(pack_vao_, from);
  if (y != 0 || rows != to_h) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, GLint(y), GLsizei(to_w), GLsizei(rows));
  }
  const auto use = [&](int i) {
    const GLuint p = resample_program_[i];
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "resample_in"), GLint(kPackUnit));
    glUniform4i(glGetUniformLocation(p, "resample_from"), GLint(fs.xn), GLint(fs.xd), GLint(fs.yn),
                GLint(fs.yd));
    glUniform4i(glGetUniformLocation(p, "resample_to"), GLint(ts.xn), GLint(ts.xd), GLint(ts.yn),
                GLint(ts.yd));
    glUniform1i(glGetUniformLocation(p, "resample_off"), off);
    return p;
  };
  if (!depth) {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    use(0);
    if (ok) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  } else {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFF);
    // The clear gives the stencil its one value, or 0 for the bits to be set into, and spares a
    // tiler the load of what the depth pass overwrites.
    if (ok) glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.0f, stencil >= 0 ? stencil : 0);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    const GLuint p = use(1);
    glUniform1i(glGetUniformLocation(p, "pack_model"), depth_model_);
    glUniform1i(glGetUniformLocation(p, "resample_write"), resample_model_);
    if (ok) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (ok && stencil < 0) {
      glDisable(GL_DEPTH_TEST);
      glEnable(GL_STENCIL_TEST);
      glStencilFunc(GL_ALWAYS, 0xFF, 0xFF);
      glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
      glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
      const GLint bit = glGetUniformLocation(use(2), "resample_bit");
      for (int i = 0; i < 8; ++i) {
        glStencilMask(1u << i);
        glUniform1i(bit, 1 << i);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      }
      glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT);
      // Nothing else here sets these: GL's initial values again.
      glStencilFunc(GL_ALWAYS, 0, 0xFFFFFFFF);
      glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    }
    // write_back() reads colour from this framebuffer object: no depth attachment left behind.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
  }
  ok = gl_ok() && ok;
  glDepthMask(depth_mask);
  glStencilMask(GLuint(stencil_mask));
  glDepthFunc(GLenum(depth_func));
  restore(saved);
  ++restores_;  // state_restores()
  if (!ok) gl_failure_ = "resampling a buffer to another scale failed in GL";
  return ok;
}

bool Targets::resample(const Surface& f, Surface& x, uint32_t y, uint32_t rows) {
  profile::Scope scope(profile::kLoad);
  return resample_pass(x.depth, f.texture, f.scale, x.texture, x.gw, x.gh, x.scale,
                       int(f.height) - int(x.height), y, rows, f.stencil);
}

bool Targets::resample_sample(uint32_t first, uint32_t count, uint32_t step) {
  gl_failure_ = nullptr;
  const uint32_t w = count < 1024 ? count : 1024, h = count == 0 ? 0 : (count + w - 1) / w;
  uint32_t* words = static_cast<uint32_t*>(malloc(size_t(w) * h * 4 + 4));
  uint32_t* back = static_cast<uint32_t*>(malloc(size_t(w) * h * 4 + 4));
  if (count == 0 || words == nullptr || back == nullptr) {
    free(words);
    free(back);
    gl_failure_ = "no memory for the resample's check";
    return false;
  }
  // As check()'s values.
  for (uint32_t i = 0; i < w * h; ++i) {
    const uint32_t n = (first + (i < count ? i : 0) * step) & 0xFFFFFF;
    words[i] = n << 8 | (255 - (n & 0xFF));
  }
  GLuint texture[2] = {};
  GLint before = 0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &before);
  glGenTextures(2, texture);
  for (int i = 0; i < 2; ++i) {
    glBindTexture(GL_TEXTURE_2D, texture[i]);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, GLsizei(w), GLsizei(h), 0, GL_DEPTH_STENCIL,
                 GL_UNSIGNED_INT_24_8, i == 0 ? words : nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glBindTexture(GL_TEXTURE_2D, GLuint(before));
  // Against what the source reads back as, which is what the way through memory would upload: a
  // sampler that does not tell two depths apart (llvmpipe's top two, tests/pica/g_targets) gives
  // the same for both ways.
  bool ok = gl_ok() && read_depth_stencil(texture[0], w, h, Scale(), words) &&
            resample_pass(true, texture[0], Scale(), texture[1], w, h, Scale(), 0, 0, h, -1) &&
            read_depth_stencil(texture[1], w, h, Scale(), back);
  glDeleteTextures(2, texture);
  uint32_t changed = 0, first_changed = 0;
  for (uint32_t i = 0; ok && i < count; ++i)
    if (back[i] != words[i] && changed++ == 0) first_changed = i;
  if (changed != 0) {
    const uint32_t i = first_changed;
    snprintf(check_line_, sizeof check_line_,
             "the resample to another scale is not exact on this GPU: %u of %u values came back "
             "changed, the first depth 0x%06X stencil 0x%02X as 0x%06X 0x%02X",
             changed, count, words[i] >> 8, words[i] & 0xFF, back[i] >> 8, back[i] & 0xFF);
    gl_failure_ = check_line_;
    ok = false;
  }
  if (!ok && gl_failure_ == nullptr) gl_failure_ = "the resample's check failed in GL";
  free(words);
  free(back);
  return ok;
}

bool Targets::resample_model() {
  if (resample_model_ != -1) return resample_model_ >= 0;
  if (!depth_model()) {
    gl_failure_ = nullptr;  // the read-back that needs it names it
    return false;
  }
  for (int m = 0; m < 3; ++m) {
    resample_model_ = m;
    // Depths over the whole range, the last one 0xFFFFFF.
    if (resample_sample(0, 65536, 257) && resample_sample(0xFFFF00, 256, 1)) return true;
    gl_failure_ = nullptr;
  }
  resample_model_ = -2;
  return false;
}

bool Targets::resample_check(uint32_t first, uint32_t count, uint32_t step) {
  held();  // the pipeline's held draw first (before_gl)
  gl_failure_ = nullptr;
  return depth_model() && resample_model() && resample_sample(first, count, step);
}

Targets::~Targets() {
  if (pack_vao_ != 0) {
    glDeleteProgram(pack_program_[0]);
    glDeleteProgram(pack_program_[1]);
    glDeleteProgram(transfer_program_);
    glDeleteProgram(transfer_copy_program_);
    glDeleteProgram(transfer_down2_program_);
    glDeleteProgram(down_program_);
    for (uint32_t p : resample_program_) glDeleteProgram(p);
    glDeleteVertexArrays(1, &pack_vao_);
    glDeleteTextures(kPacks, pack_texture_);
    glDeleteFramebuffers(kPacks, pack_fbo_);
  }
  for (Set& s : set_)
    if (s.fbo != 0) glDeleteFramebuffers(1, &s.fbo);
  for (Surface& u : surf_)
    if (u.texture != 0) glDeleteTextures(1, &u.texture);
  if (read_fbo_ != 0) glDeleteFramebuffers(1, &read_fbo_);
  for (Output& o : output_) {
    if (o.texture == 0) continue;
    glDeleteTextures(1, &o.texture);
    glDeleteFramebuffers(1, &o.fbo);
  }
  for (Copy& c : copy_) {
    if (c.texture == 0) continue;
    glDeleteTextures(1, &c.texture);
    glDeleteFramebuffers(1, &c.fbo);
  }
  for (Source& s : source_) {
    if (s.texture != 0) glDeleteTextures(1, &s.texture);
    free(s.from_memory);
  }
  if (screen_[0] != 0) glDeleteTextures(2, screen_);
}

// With native_screens on, only a pair whose memory size is a screen's, or exactly twice a
// screen's along the 240 axis, is held at the panel's size (targets.h, screen_size). With the
// default, 640x384 top and 640x480 bottom panels turned to 384x640 and 480x640, the panel's
// 240-axis size over the pair's width is 384 / 240 = 8/5, 384 / 480 = 4/5, 480 / 240 = 2/1,
// 480 / 480 = 1/1; along the rows 640 / 400 = 8/5, 640 / 320 = 2/1. Each fraction is reduced, so
// equal scales compare equal.
Scale Targets::scale_of(uint32_t w, uint32_t h) {
  if (!native_screens || (w != 240 && w != 480)) return Scale();
  const bool twice = w == 480;
  // twice_screens (targets.h): twice the screen's size along both axes, 480 GL pixels along the
  // 240 axis whatever the pair's width.
  if (twice_screens && (h == 400 || h == 320)) return twice ? Scale{1, 1, 2, 1} : Scale::k(2, 1);
  if (h != 400 && h != 320) return Scale();
  const uint32_t* size = screen_size[h == 400 ? 0 : 1];
  if (size[0] == 0 || size[1] == 0) return Scale();
  const auto gcd = [](uint32_t a, uint32_t b) {
    while (b != 0) {
      const uint32_t t = a % b;
      a = b, b = t;
    }
    return a;
  };
  const uint32_t gx = gcd(size[0], w), gy = gcd(size[1], h);
  return {size[0] / gx, w / gx, size[1] / gy, h / gy};
}

uint32_t Targets::moved(const Set& s, const pica::Framebuffer& fb) const {
  if (fb.colour_addr != s.fb.colour_addr) return 0x11D;
  if (fb.depth_addr != s.fb.depth_addr) return 0x11C;
  if (fb.width != s.fb.width || fb.height != s.fb.height) return 0x11E;
  return pica::kNumRegs;
}

bool Targets::gl_ok() {
  const GLenum error = glGetError();
  if (error != GL_NO_ERROR && gl_error_ == 0) gl_error_ = error;
  return error == GL_NO_ERROR;
}

// Only the outermost of the three counts: bind() calls sync() and write_back(), and the failure
// is the draw's, which met it in bind().
Targets::Entry::Entry(Targets& t, const char* site) : t_(t), outer_(t.site_ == nullptr) {
  if (!outer_) return;
  t.site_ = site;
  t.fail_site_ = nullptr;
  t.gl_error_ = 0;
}

Targets::Entry::~Entry() {
  if (!outer_) return;
  if (t_.gl_failure_ != nullptr) t_.fail_site_ = t_.site_;
  t_.site_ = nullptr;
}

bool Targets::gl_line(char* buf, size_t size, uint32_t frame) const {
  if (gl_failure_ == nullptr || fail_site_ == nullptr) return false;
  snprintf(buf, size, "GL: %s 0x%04X frame %u: %s", fail_site_, gl_error_, frame, gl_failure_);
  return true;
}

uint32_t Targets::bind(const pica::Gpu& gpu) {
  gl_failure_ = stop_case_ = nullptr;
  Entry entry(*this, "bind");
  pica::Framebuffer fb;
  uint32_t stop = pica::framebuffer(gpu, &fb);
  Set* cur = current_ >= 0 && set_[current_].held ? &set_[current_] : nullptr;
  if (stop == pica::kNumRegs && cur != nullptr && changed(*cur)) stop = moved(*cur, fb);
  if (stop != pica::kNumRegs) return stop;
  const uint32_t w = fb.width, h = fb.height;
  const uint64_t bytes = uint64_t(w) * h * 4;
  const Scale scale = scale_of(w, h);
  const uint32_t gw = w * scale.xn / scale.xd, gh = h * scale.yn / scale.yd;
  int i = 0;
  while (i < kSets && !(set_[i].held && moved(set_[i], fb) == pica::kNumRegs)) ++i;
  // Another framebuffer object, or buffers loaded: the pipeline's listed draws (pipeline.h
  // kLeverDirect) draw into the one bound now and read the textures as they are, so they go first.
  if (i == kSets || i != current_) held();
  bool keep[kSurfaces] = {};
  // A load that is one value is not cleared at once: its surface is due the clear (Surface::due),
  // made below in the pair's own framebuffer object, so that it is part of the pass of the draws
  // that follow. A pass of its own counts against the passes the driver keeps in flight: at the
  // 21st unfinished one the render thread sleeps until the oldest is done (measured on the RG DS,
  // Mali-G52 r25, #277). Where a buffer takes two values, one for rows from memory and one for
  // the rows of another height's buffer, the second is cleared there too, inside a scissor:
  // GL rows y to y + n - 1.
  struct Rows {
    uint32_t value, y, n;
  } part[2] = {};
  if (i == kSets) {
    const uint32_t new_at[2] = {fb.colour_addr, fb.depth_addr};
    // A buffer held already, of the same kind, address and size, is used as GL holds it: memory
    // has one buffer there, and GL holds it once. Not when the new colour and depth buffers share
    // bytes with each other: then both are loaded, as before there was a surface of its own.
    int use[2] = {-1, -1};
    const bool apart = !overlap(new_at[0], bytes, new_at[1], bytes);
    for (int b = 0; apart && b < 2; ++b)
      for (int u = 0; u < kSurfaces; ++u)
        if (surf_[u].held && !surf_[u].aside && surf_[u].depth == (b == 1) &&
            surf_[u].addr == new_at[b] && surf_[u].width == w && surf_[u].height == h)
          use[b] = u;
    // A buffer held or set aside at another height in the same place (kind, address, width and
    // scale): the memory rows both have are the same bytes, so they come from it in GL once a
    // held one is written back and dropped below (its texture keeps them); a set-aside copy stays
    // held and owed, and keeps those rows in GL. Memory row r is GL row h - 1 - r, so the rows lie
    // h - n and its height - n GL rows up, n the rows both have: whole GL rows at the scale, or it
    // is loaded as any other. A set-aside copy is preferred as the source when both match.
    int from[2] = {-1, -1};
    for (int b = 0; apart && b < 2; ++b)
      for (int u = 0; use[b] < 0 && u < kSurfaces; ++u) {
        const Surface& x = surf_[u];
        if (!x.held || x.depth != (b == 1) || x.addr != new_at[b] || x.width != w ||
            x.height == h || x.scale.xn != scale.xn || x.scale.xd != scale.xd ||
            x.scale.yn != scale.yn || x.scale.yd != scale.yd)
          continue;
        const uint32_t n = h < x.height ? h : x.height;
        if (uint64_t(h - n) * scale.yn % scale.yd == 0 &&
            uint64_t(x.height - n) * scale.yn % scale.yd == 0 && n * scale.yn % scale.yd == 0 &&
            (from[b] < 0 || x.aside))
          from[b] = u;
      }
    // Else one of another scale, its values resampled in GL to what the way through memory would
    // give (resample()). Not when that way has other bytes to bring to memory there first, and
    // not where memory is current and a clear gives the whole buffer.
    const char* refused[2] = {nullptr, nullptr};
    for (int b = 0; apart && b < 2; ++b) {
      if (use[b] >= 0 || from[b] >= 0) continue;
      for (int u = 0; u < kSurfaces; ++u) {
        const Surface& x = surf_[u];
        if (!x.held || x.depth != (b == 1) || x.addr != new_at[b] || x.width != w || x.height == h ||
            (x.scale.xn == scale.xn && x.scale.xd == scale.xd && x.scale.yn == scale.yn &&
             x.scale.yd == scale.yd))
          continue;
        const uint32_t n = h < x.height ? h : x.height;
        if (uint64_t(h - n) * scale.yn % scale.yd != 0 || uint64_t(n) * scale.yn % scale.yd != 0) {
          refused[b] = "its shared rows do not end on a GL row";
          continue;
        }
        bool other = false;
        for (int k = 0; k < kSurfaces; ++k)
          other |= k != u && surf_[k].held && surf_[k].unwritten &&
                   overlap(surf_[k].addr, uint64_t(surf_[k].width) * surf_[k].height * 4, new_at[b],
                           bytes);
        for (const Output& o : output_) other |= o.owed && overlap(o.addr, o.bytes, new_at[b], bytes);
        for (const Copy& c : copy_) other |= c.owed && overlap(c.addr, c.bytes, new_at[b], bytes);
        if (other) {
          refused[b] = "other bytes are owed to memory there";
          continue;
        }
        if (!x.aside && !x.unwritten && clear_word(new_at[b], uint32_t(bytes), b == 1, nullptr))
          continue;
        if (b == 1 && !resample_model()) {
          refused[b] = "no depth conversion for a resample";
          continue;
        }
        if (from[b] < 0 || x.aside) from[b] = u;
      }
      if (from[b] >= 0) refused[b] = nullptr;  // what kept another candidate from it
    }
    // Set-aside copies that stay owed to VRAM across this bind: the same buffer used again as
    // it is, or another height whose new buffer does not load its rows from VRAM (it reuses a
    // held buffer or takes the rows both have from a held or set-aside one in GL).
    for (int u = 0; u < kSurfaces; ++u) {
      const Surface& x = surf_[u];
      if (!x.held || !x.aside) continue;
      for (int b = 0; apart && !keep[u] && b < 2; ++b) {
        if (x.depth != (b == 1) || x.addr != new_at[b] || x.width != w) continue;
        // One of another scale only where it is the source itself or nothing is loaded.
        const bool same = x.scale.xn == scale.xn && x.scale.xd == scale.xd &&
                          x.scale.yn == scale.yn && x.scale.yd == scale.yd;
        if (x.height == h ? use[b] >= 0 : use[b] >= 0 || (same ? from[b] >= 0 : from[b] == u))
          keep[u] = true;
      }
    }
    // Other buffers held that share a byte with the new ones go to VRAM first, and are no longer
    // held: the new ones may be loaded from the same bytes. Buffers that share none stay held: GL
    // keeps what it holds, and VRAM gets it when something reads it there (sync()).
    const auto hits = [&](int u) {
      const Surface& x = surf_[u];
      if (!x.held || u == use[0] || u == use[1] || keep[u]) return false;
      const uint64_t held_bytes = uint64_t(x.width) * x.height * 4;
      return overlap(x.addr, held_bytes, new_at[0], bytes) ||
             overlap(x.addr, held_bytes, new_at[1], bytes);
    };
    // Each held pair that loses a buffer so, by the relation of its buffers to the new ones.
    if (profile::on)
      for (const Set& s : set_) {
        if (!s.held || !(hits(s.surf[0]) || hits(s.surf[1]))) continue;
        const uint64_t held_bytes = uint64_t(s.width) * s.height * 4;
        profile::OverlapKind kind;
        if (s.fb.colour_addr == fb.colour_addr && s.fb.depth_addr == fb.depth_addr)
          kind = profile::kOverlapResized;
        else if (s.fb.colour_addr == fb.colour_addr)
          kind = profile::kOverlapColourSame;
        else if (s.fb.depth_addr == fb.depth_addr)
          kind = profile::kOverlapDepthSame;
        else if (overlap(s.fb.colour_addr, held_bytes, fb.depth_addr, bytes) ||
                 overlap(s.fb.depth_addr, held_bytes, fb.colour_addr, bytes))
          kind = profile::kOverlapCrossed;
        else
          kind = profile::kOverlapPartial;
        const profile::OverlapPair pair = {s.fb.colour_addr, s.fb.depth_addr, s.width, s.height,
                                           fb.colour_addr, fb.depth_addr, fb.width, fb.height};
        profile::record_overlap(kind, pair);
      }
    for (int u = 0; u < kSurfaces; ++u) {
      if (!hits(u)) continue;
      who_ = "bind, overlaps the new buffers";
      if (!write_back(surf_[u])) return 0x111;
      drop(u, profile::kLoadOverlap);
    }
    // Each buffer not held goes to a surface not held, else the one bound longest ago, written
    // back first.
    int load[2] = {-1, -1};
    for (int b = 0; b < 2; ++b) {
      if (use[b] >= 0) continue;
      int u = -1;
      for (int k = 0; k < kSurfaces; ++k) {
        if (k == use[0] || k == use[1] || k == from[0] || k == from[1] || keep[k]) continue;
        if (u < 0 || better_slot(k, u, b == 1, gw, gh)) u = k;
      }
      Surface& x = surf_[u];
      if (x.held) {
        who_ = "bind, evicted";
        if (!write_back(x)) return 0x111;
        drop(u, profile::kLoadEvict);
      }
      allocate(x, b == 1, gw, gh);
      x.addr = new_at[b], x.width = w, x.height = h, x.gw = gw, x.gh = gh, x.scale = scale;
      use[b] = load[b] = u;
    }
    // The load reads VRAM: a transfer's output held in GL there reaches it first. Rows shared
    // with a set-aside copy come from it in GL, so only the missing rows read VRAM: the copy
    // stays owed and is not written back for them.
    for (int b = 0; b < 2; ++b) {
      if (load[b] < 0) continue;
      const Surface* f = from[b] >= 0 ? &surf_[from[b]] : nullptr;
      if (f != nullptr && f->aside) {
        const uint32_t n = h < f->height ? h : f->height;
        const uint32_t rows = h - n;
        if (rows == 0) continue;
        const uint32_t shared = n * w * 4;
        asked_by("bind, load of the rows a set-aside copy lacks");
        if (!sync(new_at[b] + shared, rows * w * 4, false)) return 0x111;
      } else if (asked_by("bind, load"), !sync(new_at[b], uint32_t(bytes), false)) {
        return 0x111;
      }
    }
    if (load[0] >= 0 || load[1] >= 0) {
      std::unique_ptr<uint32_t[]> upload;
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      for (int b = 0; b < 2; ++b) {
        if (load[b] < 0) continue;
        Surface& x = surf_[load[b]];
        const bool from_aside = from[b] >= 0 && surf_[from[b]].aside;
        const profile::LoadCause cause =
            from_aside ? profile::kLoadAside
                       : x.drop < 0 ? profile::kLoadFirst
                                    : static_cast<profile::LoadCause>(x.drop);
        // GL's first `rows` rows come from VRAM: all of them, or those the buffer of another
        // height does not have (its rows are copied in GL).
        uint32_t rows = h;
        if (from[b] >= 0) {
          const uint32_t other = surf_[from[b]].height;
          rows = h - (h < other ? h : other);
        }
        // Those rows are memory rows h - rows to h - 1, whole rows of tiles, so one run of bytes.
        // When it repeats one 32-bit word (a MemoryFill's, or any other writer's: the bytes
        // decide) the buffer is cleared to it in GL, all of it, so that a tiler loads no tile
        // of it, and the shared rows are then copied over it. Depth only at 0 or 0xFFFFFF, as for
        // a fill of a held buffer (sync()).
        bool cleared = false;
        // The stencil value the rows taken here and from the other buffer have, -2 none yet.
        int stencil = -2;
        const auto also = [&stencil](int s) { stencil = stencil == -2 || stencil == s ? s : -1; };
        if (rows != 0 && rows % 8 == 0 && (h - rows) % 8 == 0) {
          const size_t n = size_t(rows) * w * 4;
          uint32_t v;
          if (clear_word(x.addr + uint32_t(size_t(h - rows) * w * 4), uint32_t(n), b == 1, &v)) {
            if (b == 1) also(int(v >> 24));
            profile::Scope scope(profile::kLoad);
            x.due = x.one_value = true, x.value = b == 0 ? to_gl(v, true) : v;
            x.content = ++contents_;
            profile::record_load(cause, b == 1, uint64_t(n));
            profile::record(profile::kClearedLoads, "%s %ux%u, %u rows", b == 0 ? "colour" : "depth",
                            w, h, rows);
            cleared = true;
          }
        }
        // From a buffer of one value the shared rows are that value: nothing is copied where the
        // clear above gave them it, or where there are no other rows and a clear does.
        bool shared = from[b] >= 0;
        if (shared) x.one_value = cleared && surf_[from[b]].one_value && x.value == surf_[from[b]].value;
        if (shared && surf_[from[b]].one_value && rows == 0) {
          const Surface& f = surf_[from[b]];
          profile::Scope scope(profile::kLoad);
          x.due = x.one_value = true, x.value = f.value;
        }
        // Counted as resized in GL however the rows came (profile.h).
        if (shared && profile::on) ++profile::gl_resizes;
        if (shared && b == 1) {
          const Surface& f = surf_[from[b]];
          also(f.due || f.one_value ? int(f.value >> 24) : f.stencil);
        }
        if (shared && !x.one_value) {
          Surface& f = surf_[from[b]];
          const uint32_t n = h < f.height ? h : f.height;
          const uint32_t below = rows * scale.yn / scale.yd, both = n * scale.yn / scale.yd;
          if (cleared && f.due) {
            // The shared rows are one value that GL does not hold yet either: nothing is copied,
            // they are cleared over the clear of the whole buffer below.
            part[b] = {f.value, below, both};
          } else {
            if (!realize(f)) return 0x111;
            if (f.scale.xn == scale.xn && f.scale.xd == scale.xd && f.scale.yn == scale.yn &&
                f.scale.yd == scale.yd) {
              glcompat::copy_image_sub_data(
                  f.texture, GL_TEXTURE_2D, 0, 0, int32_t((f.height - n) * scale.yn / scale.yd), 0,
                  x.texture, GL_TEXTURE_2D, 0, 0, int32_t(below), 0, int32_t(gw), int32_t(both), 1);
              profile::record(profile::kGlCopies, "%s rows of another height %ux%u",
                              b == 0 ? "colour" : "depth", gw, both);
            } else {
              if (b == 1) f.stencil = f.one_value ? int(f.value >> 24) : f.stencil;
              if (!resample(f, x, below, both)) return 0x111;
              profile::record(profile::kGlCopies, "%s rows of another height and scale %ux%u%s",
                              b == 0 ? "colour" : "depth", gw, both,
                              b == 1 && f.stencil < 0 ? ", stencil bit by bit" : "");
            }
            // A clear of the whole buffer would undo the copy: only the rows below it.
            if (cleared) part[b] = {x.value, 0, below}, x.due = false;
            x.one_value = false;
          }
        }
        if (rows == 0 || cleared) {
          if (b == 1) x.stencil = stencil < 0 ? -1 : stencil;
          x.held = true;
          x.changed = x.unwritten = false;
          continue;
        }
        // Clears and GPU copies need no staging memory. Allocate on the first upload
        // and share it between colour and depth, including space for upscaling.
        const size_t pixels = size_t(w) * h;
        if (!upload) {
          const size_t extra = scale.one() ? 0 : size_t(gw) * gh;
          upload.reset(new (std::nothrow) uint32_t[pixels + extra]);
          if (!upload) {
            gl_failure_ = "out of memory for loading the buffers";
            return 0x111;
          }
        }
        uint32_t* linear = upload.get();
        uint32_t* big = scale.one() ? linear : linear + pixels;
        const uint32_t grows = rows == h ? gh : rows * scale.yn / scale.yd;
        profile::gpu_wait();
        profile::Scope scope(profile::kLoad);
        profile::record_load(cause, b == 1, uint64_t(w) * rows * 4);
        copy(vram_ + (x.addr - pica::kVramPhysical), linear, w, h, b == 0, false, rows);
        profile::record(profile::kUploadedLoads, "%s %ux%u, %u rows: %s%s%s",
                        b == 0 ? "colour" : "depth", w, h, rows, profile::load_cause_name(cause),
                        refused[b] != nullptr ? ", another scale: " : "",
                        refused[b] != nullptr ? refused[b] : "");
        if (b == 1) {
          for (size_t i = 0; i < size_t(w) * rows && stencil != -1; ++i) also(int(linear[i] & 0xFF));
          x.stencil = stencil < 0 ? -1 : stencil;
        }
        if (big != linear) upscale(linear, w, big, gw, grows, scale);
        glBindTexture(GL_TEXTURE_2D, x.texture);
        if (b == 0)
          glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(gw), GLsizei(grows), GL_RGBA,
                          GL_UNSIGNED_BYTE, big);
        else
          glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(gw), GLsizei(grows), GL_DEPTH_STENCIL,
                          GL_UNSIGNED_INT_24_8, big);
        profile::gpu_done();
        x.one_value = false;
        x.held = true;
        x.changed = x.unwritten = false;
      }
    }
    // The pair's framebuffer object: one not held, else the one bound longest ago. A pair no
    // longer held leaves its buffers held: only the framebuffer object is taken.
    i = 0;
    for (int j = 0; j < kSets; ++j) {
      if (!set_[j].held) {
        i = j;
        break;
      }
      if (set_[j].bound < set_[i].bound) i = j;
    }
    Set& s = set_[i];
    if (s.fbo == 0) glGenFramebuffers(1, &s.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s.fbo);
    if (s.tag != 0 && (gw != s.gw || gh != s.gh)) {  // a record of a buffer of another size (tag())
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
      const GLenum one = GL_COLOR_ATTACHMENT0;
      glDrawBuffers(1, &one);
      s.tag = 0;
    }
    const uint32_t texture[2] = {surf_[use[0]].texture, surf_[use[1]].texture};
    if (s.attached[0] != texture[0])
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture[0], 0);
    if (s.attached[1] != texture[1])
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D,
                             texture[1], 0);
    s.attached[0] = texture[0], s.attached[1] = texture[1];
    s.surf[0] = use[0], s.surf[1] = use[1];
    s.width = w, s.height = h, s.gw = gw, s.gh = gh, s.scale = scale;
    s.held = true;
    s.made = ++pairs_;
  }
  Set& s = set_[i];
  // The clears the pair's buffers are due, counted and timed as loads or fills before.
  for (int b = 0; b < 2; ++b) {
    Surface& u = surf(s, b);
    if (!realize(u, s.fbo)) return 0x111;
    if (part[b].n == 0) continue;
    b == 0 ? clear_colour(u, part[b].value, true, s.fbo, part[b].y, part[b].n)
           : clear_depth(u, part[b].value, true, s.fbo, part[b].y, part[b].n);
    u.one_value = false;
  }
  // A buffer that owes VRAM a flush's bytes from another pair writes them there first, as the
  // draws move to buffers that share bytes with it (as when each pair held buffers of its own):
  // draws into it may follow, and a reader then finds the flushed bytes in VRAM, not a buffer
  // drawn into after a FLUSH. Draws into the same pair again keep them owed, as before.
  // Its bytes are set aside in GL (set_aside()), not read back: the next FLUSH of the buffer
  // mostly comes before any reader, and gives them up.
  for (int b = 0; b < 2; ++b) {
    Surface& u = surf(s, b);
    if (u.unwritten && u.pair != s.made && !set_aside(s.surf[b], s.surf, keep, "pair switch"))
      return 0x111;
    u.pair = s.made;
  }
  current_ = i;
  s.bound = ++binds_;
  s.fb = fb;
  surf(s, 0).used = surf(s, 1).used = binds_;
  drawn(s, fb);
  glBindFramebuffer(GL_FRAMEBUFFER, s.fbo);
  // A GL failure is not the caller's: it stops at the flush register rather than going on.
  if (gl_ok()) return pica::kNumRegs;
  gl_failure_ = "loading or binding the buffers failed in GL";
  return 0x111;
}

bool Targets::filled(uint32_t addr, uint32_t size) const {
  for (const Fill& f : fills_)
    if (f.addr <= addr && uint64_t(addr) + size <= uint64_t(f.addr) + f.size) return true;
  return false;
}

bool Targets::clear_word(uint32_t addr, uint32_t size, bool depth, uint32_t* word) const {
  const uint8_t* from = vram_ + (addr - pica::kVramPhysical);
  uint32_t v;
  memcpy(&v, from, 4);
  if (filled(addr, size)) {
    if (profile::on) profile::fill_scan_bytes_saved += size;
  } else if (memcmp(from, from + 4, size - 4) != 0) {
    return false;
  }
  if (depth && (v & 0xFFFFFF) != 0 && (v & 0xFFFFFF) != 0xFFFFFF) return false;
  if (word != nullptr) *word = v;
  return true;
}

// Prefer a free surface of the right shape, then an unused slot, before replacing a texture.
// This keeps both screens' images across size changes at the same address. Evict a held
// surface only as a last resort, in the same least-recently-used order as before.
bool Targets::better_slot(int k, int than, bool depth, uint32_t gw, uint32_t gh) const {
  const Surface &a = surf_[k], &b = surf_[than];
  if (a.held != b.held) return !a.held;
  if (a.held) return a.used < b.used;
  const auto rank = [&](const Surface& x) {
    if (x.texture == 0) return 1;
    return x.gw == gw && x.gh == gh && x.depth == depth ? 2 : 0;
  };
  return rank(a) > rank(b);
}

void Targets::allocate(Surface& x, bool depth, uint32_t gw, uint32_t gh) {
  if (x.texture == 0) glGenTextures(1, &x.texture);
  if (x.gw != gw || x.gh != gh || x.depth != depth) {
    glBindTexture(GL_TEXTURE_2D, x.texture);
    if (!depth) {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLsizei(gw), GLsizei(gh), 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, nullptr);
      // The transfer reads the colour buffer with texelFetch (a complete texture: no
      // mipmaps, so a minification filter without them).
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, GLsizei(gw), GLsizei(gh), 0,
                   GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
      // Complete as the colour buffer is: the copy (glcompat) refuses an incomplete texture
      // (GL_INVALID_OPERATION on the default mipmap filter, seen with Mesa llvmpipe).
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
  }
  x.depth = depth, x.gw = gw, x.gh = gh;
  x.content = ++contents_;  // what the caller puts there
  x.due = false;
  x.stencil = -1;
}

bool Targets::set_aside(int u, const int keep[2], const bool* keep_surf, const char* why) {
  // A surface not held, else the one bound longest ago (written back first), not one of `keep`.
  int k = -1;
  for (int j = 0; j < kSurfaces; ++j) {
    if (j == u || j == keep[0] || j == keep[1] || (keep_surf != nullptr && keep_surf[j])) continue;
    if (k < 0 || better_slot(j, k, surf_[u].depth, surf_[u].gw, surf_[u].gh)) k = j;
  }
  Surface& a = surf_[k];
  if (a.held) {
    who_ = "pair switch, evicted for a set-aside copy";
    if (!write_back(a)) return false;
    drop(k, profile::kLoadEvict);
    a.aside = false;
  }
  Surface& x = surf_[u];
  GLint was = 0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
  allocate(a, x.depth, x.gw, x.gh);
  glBindTexture(GL_TEXTURE_2D, GLuint(was));
  // A buffer that is due a clear: so is its copy, and nothing is copied.
  a.due = x.due;
  if (!x.due)
    glcompat::copy_image_sub_data(x.texture, GL_TEXTURE_2D, 0, 0, 0, 0, a.texture, GL_TEXTURE_2D,
                                  0, 0, 0, 0, int32_t(x.gw), int32_t(x.gh), 1);
  if (!gl_ok()) {
    gl_failure_ = "setting a buffer's flushed bytes aside failed in GL";
    return false;
  }
  a.addr = x.addr, a.width = x.width, a.height = x.height, a.scale = x.scale;
  a.held = a.unwritten = a.aside = true;
  a.changed = false;
  a.one_value = x.one_value, a.value = x.value;
  a.content = x.content;
  a.stencil = x.stencil;
  a.used = x.used, a.pair = 0;
  x.unwritten = false;
  if (profile::on) ++profile::gl_asides;
  profile::record(profile::kGlCopies, "%s set aside, %s %ux%u", x.depth ? "depth" : "colour", why,
                  x.gw, x.gh);
  return true;
}

void Targets::release(int u) {
  Surface& x = surf_[u];
  x.held = x.changed = x.unwritten = x.aside = false;
}

void Targets::drop(int u, int cause) {
  Surface& x = surf_[u];
  x.held = x.changed = x.aside = false;
  x.drop = cause;
  for (Set& s : set_)
    if (s.held && (s.surf[0] == u || s.surf[1] == u)) s.held = false;
}

bool Targets::redraw(const pica::Gpu& gpu) {
  if (current_ < 0 || !set_[current_].held) return false;
  Set& s = set_[current_];
  pica::Framebuffer fb;
  if (pica::framebuffer(gpu, &fb) != pica::kNumRegs || moved(s, fb) != pica::kNumRegs) return false;
  if (surf(s, 0).due || surf(s, 1).due) return false;  // bind() clears them
  // What bind() does for the pair it finds held (below the load), but the bind of its framebuffer
  // object, which is bound still.
  s.bound = ++binds_;
  s.fb = fb;
  surf(s, 0).used = surf(s, 1).used = binds_;
  drawn(s, fb);
  return true;
}

void Targets::drawn(Set& s, const pica::Framebuffer& fb) {
  const bool write[2] = {bool(fb.colour_write), bool(fb.depth_write || fb.stencil_write)};
  for (int b = 0; b < 2; ++b) {
    Surface& u = surf(s, b);
    u.changed |= write[b];
    u.one_value &= !write[b];
    if (b == 1 && fb.stencil_write && fb.stencil_test) u.stencil = -1;
    if (write[b]) u.content = ++contents_;
  }
}

void Targets::tag(uint32_t texture) {
  if (current_ < 0) return;
  Set& s = set_[current_];
  if (s.tag == texture) return;
  held();  // the listed draws (pipeline.h kLeverDirect) draw into the attachments as they are
  // bind() left s.fbo bound.
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, texture, 0);
  const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
  glDrawBuffers(texture != 0 ? 2 : 1, both);
  s.tag = texture;
}

bool Targets::flush(const pica::Gpu& gpu, uint32_t* stop) {
  gl_failure_ = stop_case_ = nullptr;
  if (current_ < 0 || !set_[current_].held) return true;
  Set& s = set_[current_];
  if (!changed(s)) return true;
  profile::Scope scope(profile::kFlush);
  pica::Framebuffer fb;
  *stop = pica::framebuffer(gpu, &fb);
  if (*stop == pica::kNumRegs) *stop = moved(s, fb);
  if (*stop != pica::kNumRegs) return false;
  // Nothing is copied, in GL or out of it. The buffers that changed owe VRAM their bytes, which
  // the write-back reads from the buffers themselves; while no draw follows, those are the
  // flushed bytes.
  for (int i = 0; i < 2; ++i) {
    Surface& u = surf(s, i);
    // A set-aside copy of what an earlier flush left there is superseded: given up when it is the
    // same buffer, else written to VRAM first (it holds bytes this flush does not).
    for (int k = 0; u.changed && k < kSurfaces; ++k) {
      Surface& a = surf_[k];
      if (!a.held || !a.aside ||
          !overlap(a.addr, uint64_t(a.width) * a.height * 4, u.addr, uint64_t(u.width) * u.height * 4))
        continue;
      if (a.depth == u.depth && a.addr == u.addr && a.width == u.width && a.height == u.height) {
        release(k);
        continue;
      }
      held();  // the pipeline's held draw first (before_gl)
      who_ = "FLUSH over an older set-aside copy";
      if (!write_back(a)) {
        *stop = 0x111;
        return false;
      }
      release(k);
    }
    u.unwritten |= u.changed;
    u.changed = false;
  }
  return true;
}

bool Targets::invalidate(const pica::Gpu&, uint32_t* stop) {
  gl_failure_ = stop_case_ = nullptr;
  Entry entry(*this, "invalidate");
  if (current_ < 0 || !set_[current_].held) return true;
  Set& s = set_[current_];
  if (!changed(s)) return true;
  *stop = 0x110;
  // A buffer flushed and drawn into since: the flushed bytes are no longer held anywhere, so the
  // INVALIDATE that would drop the later draws stops by name.
  if (after_flush(surf(s, 0)) || after_flush(surf(s, 1))) {
    stop_case_ = "FRAMEBUFFER_INVALIDATE (0x110) after draws that follow a FLUSH";
    return false;
  }
  held();  // the pipeline's held draw first (before_gl)
  who_ = "FRAMEBUFFER_INVALIDATE";
  if (!write_back(surf(s, 0)) || !write_back(surf(s, 1))) return false;
  const int pair[2] = {s.surf[0], s.surf[1]};
  for (int u : pair) drop(u, profile::kLoadInvalidate);
  return true;
}

bool Targets::sync(uint32_t addr, uint32_t size, bool write, const uint8_t* bytes,
                   const pica::TexUnit* texture, int one_word) {
  // Before anything else: the caller writes there after this, whatever this returns.
  if (write) forget_source(addr, size);
  return sync_held(addr, size, write, bytes, texture, one_word);
}

bool Targets::write_record(uint32_t addr, uint32_t size, const uint8_t* bytes, int one_word) {
  if (size == 0) return sync(addr, size, true, bytes, nullptr, one_word);
  uint8_t* to = memory(addr, size);
  if (to == nullptr || !sync_held(addr, size, true, bytes, nullptr, one_word)) return false;
  // Test after sync: a write-back there can change VRAM. When VRAM also repeats
  // one word, the first four bytes decide it.
  const bool fill = addr < kFcramPhysical && one_word == 1 && size >= 4 && size % 4 == 0;
  if (fill && filled(addr, size) && memcmp(to, bytes, 4) == 0) {
    if (profile::on) profile::fill_copy_bytes_saved += size;
    return true;
  }
  forget_source(addr, size);
  if (fill) {
    fill_record::expand(to, bytes, size);
    fills_[next_fill_] = {addr, size};
    next_fill_ = (next_fill_ + 1) % kSurfaces;
  } else {
    memcpy(to, bytes, size);
  }
  return true;
}

void Targets::forget_source(uint32_t addr, uint32_t size) {
  if (addr < kFcramPhysical)
    for (Fill& f : fills_)
      if (overlap(addr, size, f.addr, f.size)) f.size = 0;
  for (Source& s : source_) {
    const uint64_t bytes = uint64_t(s.width) * s.height * 4;
    if (s.texture == 0 || !overlap(addr, size, s.addr, bytes)) continue;
    const uint64_t first = addr > s.addr ? addr - s.addr : 0;
    const uint64_t end = uint64_t(addr) + size - s.addr;
    const uint64_t tile = 8 * 8 * 4;
    const uint64_t a = first / tile, b = ((end < bytes ? end : bytes) + tile - 1) / tile;
    memset(s.from_memory + a, 0, size_t(b - a));
  }
}

Targets::Source* Targets::source(uint32_t addr, uint32_t width, uint32_t height) {
  Source* s = nullptr;
  for (Source& x : source_)
    if (x.texture != 0 && x.addr == addr && x.width == width && x.height == height) s = &x;
  if (s == nullptr) {
    s = &source_[0];
    for (Source& x : source_)
      if (x.used < s->used) s = &x;  // a free one has 0
    const size_t tiles = size_t(width / 8) * (height / 8);
    // A texture of this size is kept: only its tiles are another input's.
    if (s->texture == 0 || s->width != width || s->height != height) {
      uint8_t* from_memory = static_cast<uint8_t*>(realloc(s->from_memory, tiles));
      if (from_memory == nullptr) return nullptr;
      s->from_memory = from_memory;
      if (s->texture != 0) glDeleteTextures(1, &s->texture);
      glGenTextures(1, &s->texture);
      glBindTexture(GL_TEXTURE_2D, s->texture);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GLsizei(width), GLsizei(height));
      s->width = width, s->height = height;
    }
    s->addr = addr;
    memset(s->from_memory, 0, tiles);
  }
  s->used = ++sources_;
  return s;
}

bool Targets::upload_source(Source& s) {
  const uint32_t tw = s.width / 8, th = s.height / 8;
  const uint8_t* from = memory(s.addr, s.width * s.height * 4);
  uint32_t* linear = nullptr;
  // Rectangles of stale tiles: a run along a row of tiles, taken down over the rows of tiles
  // that have all of it stale.
  for (uint32_t ty = 0; ty < th; ++ty)
    for (uint32_t tx = 0; tx < tw; ++tx) {
      if (s.from_memory[ty * tw + tx] != 0) continue;
      uint32_t tx1 = tx + 1, ty1 = ty + 1;
      while (tx1 < tw && s.from_memory[ty * tw + tx1] == 0) ++tx1;
      while (ty1 < th && memchr(s.from_memory + ty1 * tw + tx, 1, tx1 - tx) == nullptr) ++ty1;
      for (uint32_t r = ty; r < ty1; ++r) memset(s.from_memory + r * tw + tx, 1, tx1 - tx);
      if (linear == nullptr) {
        linear = static_cast<uint32_t*>(malloc(size_t(s.width) * s.height * 4));
        if (linear == nullptr) return false;
      }
      const uint32_t x0 = tx * 8, w = (tx1 - tx) * 8, h = (ty1 - ty) * 8;
      // GL's row j is the memory row ty1 * 8 - 1 - j (as copy() turns a whole image).
      for (uint32_t j = 0; j < h; ++j)
        for (uint32_t i = 0; i < w; ++i) {
          uint32_t v;
          memcpy(&v, from + 4 * size_t(pica::tiled_index(x0 + i, ty1 * 8 - 1 - j, s.width)), 4);
          linear[size_t(j) * w + i] = to_gl(v, true);
        }
      glTexSubImage2D(GL_TEXTURE_2D, 0, GLint(x0), GLint(s.height - ty1 * 8), GLsizei(w),
                      GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, linear);
      if (profile::on) profile::gl_source_tiles += uint64_t(tx1 - tx) * (ty1 - ty);
    }
  free(linear);
  return true;
}

bool Targets::holds(uint32_t addr, uint32_t size) const {
  for (const Surface& u : surf_)
    if (u.held && overlap(addr, size, u.addr, uint64_t(u.width) * u.height * 4)) return true;
  for (const Output& o : output_)
    if (o.owed && overlap(addr, size, o.addr, o.bytes)) return true;
  for (const Copy& c : copy_)
    if (c.owed && overlap(addr, size, c.addr, c.bytes)) return true;
  return false;
}

bool Targets::sync_held(uint32_t addr, uint32_t size, bool write, const uint8_t* bytes,
                        const pica::TexUnit* texture, int one_word) {
  gl_failure_ = stop_case_ = nullptr;
  Entry entry(*this, "sync");
  const uint64_t end = uint64_t(addr) + size;
  const char* const who = asker_ != nullptr ? asker_
                          : write            ? "memory write"
                          : texture != nullptr ? "texture read"
                                               : "vertex or index read";
  asker_ = nullptr;
  // Everything below needs a byte that GL holds: a held buffer's, or an owed output's or copy's.
  // Most reads and memory records are of vertices and textures that meet none (a record each,
  // and several ranges a draw), and the walk over pairs and groups was 3 % of the render thread
  // (RG DS, in play).
  if (!holds(addr, size)) return true;
  // Only the pair bound last can hold changes not flushed (bind() stops before it moves away).
  if (write && current_ >= 0) {
    const Set& s = set_[current_];
    const uint64_t bytes = uint64_t(s.width) * s.height * 4;
    if (s.held && changed(s) &&
        (overlap(addr, size, s.fb.colour_addr, bytes) || overlap(addr, size, s.fb.depth_addr, bytes)))
      return false;
  }
  // A fill of a whole held colour buffer: GL clears it to the same colour, and it stays held
  // (memory gets the bytes from the writer). A buffer drawn into since its flush is the current
  // pair's, which the writer may not meet (above).
  // A writer of all of a set-aside copy's bytes supersedes them.
  for (int k = 0; write && k < kSurfaces; ++k) {
    const Surface& a = surf_[k];
    if (a.held && a.aside && addr <= a.addr &&
        uint64_t(a.addr) + uint64_t(a.width) * a.height * 4 <= end)
      release(k);
  }
  bool filled[kSurfaces] = {};
  if (write && bytes != nullptr && size >= 4 && size % 4 == 0 &&
      (one_word < 0 ? memcmp(bytes, bytes + 4, size - 4) == 0 : one_word != 0))
    for (int k = 0; k < kSurfaces; ++k) {
      Surface& u = surf_[k];
      if (!u.held || u.changed || u.addr < addr ||
          uint64_t(u.addr) + uint64_t(u.width) * u.height * 4 > uint64_t(addr) + size)
        continue;
      uint32_t v;
      // A FILL supplies only the first word. Rotate it when a surface starts
      // partway through a repeated little-endian word in a MEMORY record.
      memcpy(&v, bytes, 4);
      v = std::rotr(v, int((u.addr - addr) % 4) * 8);
      // A depth buffer only at depth 0 or 0xFFFFFF: GL's 0.0 and 1.0, which its conversion to
      // 24 bits gives exactly; a float between may round to a neighbour.
      if (u.depth && (v & 0xFFFFFF) != 0 && (v & 0xFFFFFF) != 0xFFFFFF) continue;
      held();  // the pipeline's held draw first (before_gl)
      // Nothing in GL yet: the next fill or a new load mostly comes before any use.
      u.due = u.one_value = true, u.value = u.depth ? v : to_gl(v, true);
      u.content = ++contents_;
      u.stencil = u.depth ? int(v >> 24) : -1;
      u.unwritten = false;
      filled[k] = true;
      if (profile::on) ++profile::gl_fills;
    }
  // A pair goes to VRAM and is dropped as a whole, as each held pair once held its own two
  // buffers: the held pairs, and each held buffer in no held pair on its own.
  bool hit[kSurfaces];
  for (int k = 0; k < kSurfaces; ++k)
    hit[k] = !filled[k] && surf_[k].held &&
             overlap(addr, size, surf_[k].addr, uint64_t(surf_[k].width) * surf_[k].height * 4);
  int group[kSets + kSurfaces][2], groups = 0;
  bool paired[kSurfaces] = {};
  for (const Set& p : set_) {
    if (!p.held) continue;
    group[groups][0] = p.surf[0], group[groups][1] = p.surf[1], ++groups;
    paired[p.surf[0]] = paired[p.surf[1]] = true;
  }
  for (int k = 0; k < kSurfaces; ++k)
    if (surf_[k].held && !paired[k]) group[groups][0] = k, group[groups][1] = -1, ++groups;
  for (int n = 0; n < groups; ++n) {
    bool met = false, owed = false, after = false;
    for (int k : group[n]) {
      if (k < 0) continue;
      met |= hit[k];
      owed |= hit[k] && surf_[k].unwritten;
      after |= after_flush(surf_[k]);
    }
    // A writer that meets a held buffer drops its pair (below), so everything a flush left is
    // written back first: nothing may stay unwritten once nothing is held.
    if ((owed || (write && met)) && after) {
      // A reader of a buffer flushed and drawn into since (a writer stops above): it would see
      // the flushed bytes, which are no longer held anywhere.
      snprintf(stop_line_, sizeof stop_line_,
               "read of 0x%08X+0x%X in render targets drawn into after a FLUSH", addr, size);
      stop_case_ = stop_line_;
      return false;
    }
    if (owed || (write && met)) {
      held();  // the pipeline's held draw first (before_gl)
      who_ = who;
      for (int k : group[n])
        if (k >= 0 && !write_back(surf_[k])) return false;
    }
    if (write && met)
      for (int k : group[n])
        if (k >= 0 && surf_[k].held) drop(k, profile::kLoadWrite);
  }
  // A transfer's output held in GL reaches memory before anything reads it, or writes part of
  // it; a writer of all of it makes it nothing.
  for (Output& o : output_) {
    if (!o.owed || !overlap(addr, size, o.addr, o.bytes)) continue;
    if (write && addr <= o.addr && uint64_t(o.addr) + o.bytes <= end) o.owed = false;
    else if (held(), who_ = who, !write_output(o)) return false;  // the held draw first, as above
  }
  // A TextureCopy held in GL the same, but for a texture that takes it in GL (copies_in()).
  for (Copy& c : copy_) {
    if (!c.owed || !overlap(addr, size, c.addr, c.bytes)) continue;
    if (!write && texture != nullptr && fits(c, *texture)) continue;
    if (write && addr <= c.addr && uint64_t(c.addr) + c.bytes <= end) c.owed = false;
    else if (held(), who_ = who, !write_copy(c)) return false;
  }
  return true;
}

bool Targets::fits(const Copy& c, const pica::TexUnit& t) {
  // RGBA8 (TYPE 0): 4 bytes a pixel, 8x8 tiles one after the other along a row of tiles.
  const uint64_t line = uint64_t(t.width) * 32, level0 = uint64_t(t.width) * t.height * 4;
  if (t.format != 0 || c.stride != line || c.width > t.width || c.addr < t.addr) return false;
  const uint64_t off = c.addr - t.addr;
  return off % line == 0 && off / line * 8 + c.height <= t.height && off + c.bytes <= level0;
}

int Targets::copies_in(const pica::TexUnit& t, HeldCopy* out, int max) const {
  int n = 0;
  for (const Copy& c : copy_) {
    if (!c.owed || !fits(c, t) || n == max) continue;
    // Memory row r0 + r of the image (r0 the copy's first) is GL row t.height - 1 - r0 - r; the
    // copy's GL row y is its memory row height - 1 - y.
    const uint32_t r0 = (c.addr - t.addr) / c.stride * 8;
    HeldCopy h = {c.texture, 0, t.height - r0 - c.height, c.width, c.height, c.made};
    int i = n++;
    for (; i > 0 && out[i - 1].made > h.made; --i) out[i] = out[i - 1];
    out[i] = h;
  }
  return n;
}

bool Targets::texture_copy(const pica::TextureCopy& c, uint32_t src, uint32_t in_bytes,
                           uint32_t dst, uint32_t out_bytes, bool* done) {
  held();  // the pipeline's held draw first (before_gl)
  gl_failure_ = stop_case_ = nullptr;
  *done = false;
  declined_ = "";
  int i = 0;
  while (i < kSurfaces && !(surf_[i].held && !surf_[i].depth && surf_[i].unwritten &&
                            !surf_[i].changed && surf_[i].addr == src &&
                            uint64_t(surf_[i].width) * surf_[i].height * 4 == in_bytes))
    ++i;
  if (i == kSurfaces) return decline("no held colour buffer of the source's address and size owes a flush");
  if (memory(dst, out_bytes) == nullptr) return decline("destination outside the targets' memory");
  const Surface& u = surf_[i];
  // transfer.h: widths and gaps in units of 16 bytes; flags bit 2: gaps used.
  const uint32_t in_w = (c.in_dim & 0xFFFF) * 16, in_gap = (c.in_dim >> 16) * 16;
  const uint32_t out_w = (c.out_dim & 0xFFFF) * 16, out_gap = (c.out_dim >> 16) * 16;
  const uint32_t line = u.width * 32;  // a row of 8x8 tiles, 4 bytes a pixel
  if (c.flags != 0xC || c.size != in_bytes || in_w != line || in_gap != 0 || out_w != line ||
      out_gap % 256 != 0)
    return decline("not the buffer's whole rows of tiles");
  for (int j = 0; j < kSurfaces; ++j) {
    const Surface& v = surf_[j];
    if (!v.held) continue;
    const uint64_t bytes = uint64_t(v.width) * v.height * 4;
    if (j != i && v.unwritten && overlap(src, in_bytes, v.addr, bytes))
      return decline("another held buffer owes bytes of the source");
    if (overlap(dst, out_bytes, v.addr, bytes))
      return decline("a held buffer shares bytes with the destination");
  }
  for (const Output& o : output_)
    if (o.owed && overlap(src, in_bytes, o.addr, o.bytes))
      return decline("a held transfer output shares bytes with the source");
  for (const Copy& k : copy_)
    if (k.owed && overlap(src, in_bytes, k.addr, k.bytes))
      return decline("a held copy shares bytes with the source");
  if (!passes() ||
      (asked_by("TextureCopy in GL, destination"), !sync_held(dst, out_bytes, true, nullptr, nullptr)))
    return false;
  profile::Scope scope(profile::kTransfer);
  // The copy's texture: the one this destination had, else one not owed, else the one made
  // longest ago, written to memory first.
  int k = 0;
  while (k < kCopies && !(copy_[k].texture != 0 && copy_[k].addr == dst &&
                          copy_[k].width == u.width && copy_[k].height == u.height))
    ++k;
  if (k == kCopies) {
    k = 0;
    for (int j = 0; j < kCopies; ++j) {
      if (!copy_[j].owed) {
        k = j;
        break;
      }
      if (copy_[j].made < copy_[k].made) k = j;
    }
    who_ = "TextureCopy, copy slot reused";
    if (copy_[k].owed && !write_copy(copy_[k])) return false;
  }
  Copy& o = copy_[k];
  if (o.texture == 0) {
    glGenTextures(1, &o.texture);
    glGenFramebuffers(1, &o.fbo);
  }
  if (o.addr != dst || o.width != u.width || o.height != u.height) {
    Saved saved;
    save(&saved);
    colour_target(o.texture, o.fbo, u.width, u.height);
    // Complete, so that the copy into the cache's texture (glcompat) takes it.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    restore(saved);
    ++restores_;  // state_restores()
    o.addr = dst, o.width = u.width, o.height = u.height;
    o.content = 0;
    o.input.clear();
  }
  o.bytes = out_bytes, o.stride = line + out_gap;
  // The buffer as it was copied last, so the same texels: the game copies one buffer twice over
  // where draw-once draws the second eye's only once. A texture that holds them already stays, one
  // that another copy holds is copied, and only else is the pass made: 3 of 6 such passes a
  // picture of a recorded play fall away (#277).
  if (o.content != u.content) {
    const Copy* same = nullptr;
    for (const Copy& other : copy_)
      if (other.content == u.content && other.width == u.width && other.height == u.height)
        same = &other;
    o.content = 0;  // not known while it is written
    o.input.clear();
    // At 1x the reduction is an identity. Only vkgl takes the shortcut from a
    // live render target. On GLES this copy intermittently changed the saved
    // state in g_once's identical-eyes case (#354), even after glFlush.
#ifdef MSR_VULKAN
    const bool direct = u.scale.one();
#else
    constexpr bool direct = false;
#endif
    if (same != nullptr || direct) {
      if (same == nullptr && !realize(surf_[i])) return false;
      const GLuint from = same != nullptr ? same->texture : u.texture;
      glcompat::copy_image_sub_data(from, GL_TEXTURE_2D, 0, 0, 0, 0, o.texture,
                                    GL_TEXTURE_2D, 0, 0, 0, 0, GLsizei(u.width), GLsizei(u.height), 1);
      profile::record(profile::kGlCopies, same != nullptr ? "TextureCopy from another %ux%u"
                                                         : "TextureCopy direct %ux%u",
                      u.width, u.height);
      if (!gl_ok()) {
        gl_failure_ = "copying RGBA8 texels into a TextureCopy failed in GL";
        return false;
      }
    } else {
      // Use the write-back pass for scaled buffers and for live GLES surfaces.
      profile::record(profile::kGlCopies, "TextureCopy pass %ux%u", u.width, u.height);
      if (!realize(surf_[i])) return false;
      if (!read_colour(u.texture, u.width, u.height, u.scale, nullptr, o.fbo)) {
        gl_failure_ = "the TextureCopy's reduction into its texture failed in GL";
        return false;
      }
    }
    o.content = u.content;
  }
  o.owed = true;
  o.made = ++copies_;
  *done = true;
  return true;
}

// The copy's bytes to memory: tiled as the buffer was, each row of tiles at its stride; the
// gaps are not written.
bool Targets::write_copy(Copy& c) {
  uint8_t* to = memory(c.addr, c.bytes);
  const size_t n = size_t(c.width) * c.height;
  uint32_t* linear = static_cast<uint32_t*>(malloc(n * 4));
  uint8_t* tiled = static_cast<uint8_t*>(malloc(n * 4));
  if (to == nullptr || linear == nullptr || tiled == nullptr) {
    free(linear);
    free(tiled);
    gl_failure_ = "out of memory for the TextureCopy's read-back";
    return false;
  }
  profile::gpu_wait();
  profile::record(profile::kReadBacks, "copy %ux%u: %s", c.width, c.height, who_);
  GLint read = 0;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, c.fbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  {
    profile::Scope scope(profile::kReadColour);
    glReadPixels(0, 0, GLsizei(c.width), GLsizei(c.height), GL_RGBA, GL_UNSIGNED_BYTE, linear);
  }
  glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
  const bool ok = gl_ok();
  if (ok) {
    profile::Scope scope(profile::kDetileColour);
    copy(tiled, linear, c.width, c.height, true, true);
    const size_t line = size_t(c.width) * 32;
    for (uint32_t row = 0; row < c.height / 8; ++row)
      memcpy(to + size_t(row) * c.stride, tiled + row * line, line);
    // The rows of tiles only: the gaps keep their bytes.
    for (uint32_t row = 0; row < c.height / 8; ++row)
      forget_source(c.addr + row * c.stride, uint32_t(line));
  }
  free(linear);
  free(tiled);
  if (watcher_ != nullptr && ok) watcher_->written(c.addr, c.bytes);
  if (!ok) {
    gl_failure_ = "glReadPixels of the TextureCopy's texture failed";
    return false;
  }
  c.owed = false;
  return true;
}

// A tiled to tiled RGBA8 to RGBA8 transfer with the 2x2 downscale from held TextureCopy
// destinations (transfer()): each held copy that overlaps the input maps its RGBA8 texture onto
// whole tile rows of the transfer's input image when its tile-row stride and address match the
// transfer's tiles and its span lies inside the input. The pass samples the newest copy's own
// texture when that copy is the whole input; else a source texture of the input (Source), where
// the tiles no held copy covers come from memory, and then each held copy's texture over its part
// of the output, oldest first, so the newest copy wins. A tile from memory stays in the source
// texture until memory there is written (forget_source()). The 2x2 downscale renders into a Copy
// held in GL as a TextureCopy's destination is, so copies_in() gives it to the cache of textures
// and sync() or finish() writes it to memory. Any held copy overlapping the input that does not
// map this way, any other held state in the source or destination, or no held copy at all runs
// on the CPU.
bool Targets::transfer_downscale2(const pica::Transfer& t, uint32_t src, uint32_t in_bytes,
                                  uint32_t dst, uint32_t out_bytes, bool* done) {
  *done = false;
  const uint32_t out_w = t.in_w / 2, out_h = t.in_h / 2;
  if (t.out_w != t.in_w || t.out_h != t.in_h || out_w % 8 != 0 || out_h % 8 != 0 ||
      in_bytes != uint64_t(t.in_w) * t.in_h * 4 ||
      out_bytes != uint64_t(out_w) * out_h * 4 || memory(src, in_bytes) == nullptr ||
      memory(dst, out_bytes) == nullptr)
    return true;
  Part srcs[kCopies];
  bool is_src[kCopies] = {};
  int n = 0;
  const uint64_t in_end = uint64_t(src) + in_bytes, row = uint64_t(t.in_w) * 32;
  for (int k = 0; k < kCopies; ++k) {
    const Copy& c = copy_[k];
    if (!c.owed || !overlap(c.addr, c.bytes, src, in_bytes)) continue;
    if (c.texture == 0 || c.addr < src || uint64_t(c.addr) + c.bytes > in_end ||
        c.width % 8 != 0 || c.height % 8 != 0 || c.stride != row)
      return true;
    const uint64_t off = c.addr - src;
    if (off % 256 != 0) return true;
    const uint32_t x = uint32_t((off % row) / 256) * 8;
    const uint32_t y = uint32_t(off / row) * 8;
    if (x + c.width > t.in_w || y + c.height > t.in_h) return true;
    srcs[n++] = {k, x, y};
    is_src[k] = true;
  }
  if (n == 0) return true;
  for (int j = 0; j < kSurfaces; ++j) {
    const Surface& u = surf_[j];
    if (!u.held) continue;
    const uint64_t bytes = uint64_t(u.width) * u.height * 4;
    if (overlap(src, in_bytes, u.addr, bytes) || overlap(dst, out_bytes, u.addr, bytes))
      return true;
  }
  for (const Output& o : output_)
    if (o.owed && overlap(src, in_bytes, o.addr, o.bytes)) return true;
  // The output's Copy slot: this destination's, else one not owed and not a source, else the
  // oldest one that is not a source, written to memory first.
  int out_k = 0;
  while (out_k < kCopies &&
         !(copy_[out_k].texture != 0 && copy_[out_k].addr == dst &&
           copy_[out_k].width == out_w && copy_[out_k].height == out_h))
    ++out_k;
  if (out_k == kCopies) {
    out_k = -1;
    for (int j = 0; j < kCopies; ++j) {
      if (is_src[j]) continue;
      if (!copy_[j].owed) {
        out_k = j;
        break;
      }
      if (out_k < 0 || copy_[j].made < copy_[out_k].made) out_k = j;
    }
  }
  if (out_k < 0) return true;
  if (!passes() || (asked_by("2x2 downscale in GL, destination"),
                    !sync_held(dst, out_bytes, true, nullptr, nullptr)))
    return false;
  who_ = "2x2 downscale in GL, copy slot reused";
  if (copy_[out_k].owed && !write_copy(copy_[out_k])) return false;
  profile::Scope scope(profile::kTransfer);
  Copy& o = copy_[out_k];
  Saved saved;
  save(&saved);  // leaves unit kPackUnit active
  const bool fresh = o.texture == 0;
  if (fresh) {
    glGenTextures(1, &o.texture);
    glGenFramebuffers(1, &o.fbo);
  }
  if (fresh || o.width != out_w || o.height != out_h) {
    o.content = 0;
    o.input.clear();
    colour_target(o.texture, o.fbo, out_w, out_h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  o.addr = dst, o.width = out_w, o.height = out_h;
  o.bytes = out_bytes, o.stride = out_w * 32;
  // Oldest copy first, so that a newer copy over the same tiles wins.
  for (int i = 1; i < n; ++i) {
    const Part s = srcs[i];
    int j = i;
    for (; j > 0 && copy_[srcs[j - 1].k].made > copy_[s.k].made; --j) srcs[j] = srcs[j - 1];
    srcs[j] = s;
  }
  // What the passes sample. When the newest copy is the whole input, its texture alone. Otherwise
  // the input's source texture first, for the tiles no copy covers, from memory (the copies did
  // not write them), only those that changed since they were last uploaded; then each copy's own
  // texture over its part of the output, nothing copied.
  const Copy& newest = copy_[srcs[n - 1].k];
  const bool whole = newest.width == t.in_w && newest.height == t.in_h;
  // The same parts, place for place, and the same bytes of memory around them give the same
  // output: the second eye's chain of downscales starts from the first's copy where draw-once
  // draws it only once. A texture that holds the output stays, one that another copy holds is
  // copied, and only else is the pass made: all 3 passes of one of the 2 such chains a picture of
  // a recorded play fall away (#277).
  down2_input(t, src, whole ? &srcs[n - 1] : srcs, whole ? 1 : n, &down2_next_);
  const Copy* same = nullptr;
  for (const Copy& other : copy_)
    if (!down2_next_.empty() && other.input == down2_next_) same = &other;
  Source* from = nullptr;
  bool ok = true;
  if (down2_next_.empty() || o.input != down2_next_) {
    o.input.clear();  // not known while it is written
    if (same != nullptr) {
      glcompat::copy_image_sub_data(same->texture, GL_TEXTURE_2D, 0, 0, 0, 0, o.texture,
                                    GL_TEXTURE_2D, 0, 0, 0, 0, GLsizei(out_w), GLsizei(out_h), 1);
      profile::record(profile::kGlCopies, "2x2 downscale from another %ux%u", out_w, out_h);
      o.content = same->content;
    } else {
      o.content = 0;
      if (profile::on) ++profile::gl_transfer_passes;
      if (!whole) {
        from = source(src, t.in_w, t.in_h);
        const char* why = from == nullptr ? "out of memory for the 2x2 transfer's source" : nullptr;
        if (why == nullptr) {
          glBindTexture(GL_TEXTURE_2D, from->texture);
          glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
          // A covered tile is not uploaded, and is not memory's in the source texture.
          const auto mark = [&](uint8_t v) {
            for (int i = 0; i < n; ++i) {
              const Copy& c = copy_[srcs[i].k];
              for (uint32_t row = 0; row < c.height / 8; ++row)
                memset(from->from_memory + (srcs[i].y / 8 + row) * (t.in_w / 8) + srcs[i].x / 8, v,
                       c.width / 8);
            }
          };
          mark(1);
          if (!upload_source(*from)) why = "out of memory for the 2x2 transfer's source";
          mark(0);
        }
        if (why != nullptr) {
          restore(saved);
          ++restores_;  // state_restores()
          gl_failure_ = why;
          return false;
        }
      }
      glBindFramebuffer(GL_FRAMEBUFFER, o.fbo);
      ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
      glViewport(0, 0, GLsizei(out_w), GLsizei(out_h));
      pass_state(pack_vao_, whole ? newest.texture : from->texture);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      glUseProgram(transfer_down2_program_);
      glUniform1i(glGetUniformLocation(transfer_down2_program_, "transfer_in"), GLint(kPackUnit));
      const GLint at = glGetUniformLocation(transfer_down2_program_, "transfer_at");
      glUniform2i(at, 0, 0);
      const GLfloat none[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      if (ok) glClearBufferfv(GL_COLOR, 0, none);
      if (ok) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      // Oldest first: a newer copy over the same tiles wins. A copy's part starts at input GL pixel
      // (x, in_h - y - height), and its tiles are even along both axes.
      for (int i = 0; ok && !whole && i < n; ++i) {
        const Part& s = srcs[i];
        const Copy& c = copy_[s.k];
        const GLint x = GLint(s.x), y = GLint(t.in_h - s.y - c.height);
        glViewport(x / 2, y / 2, GLsizei(c.width / 2), GLsizei(c.height / 2));
        glBindTexture(GL_TEXTURE_2D, c.texture);
        glUniform2i(at, x, y);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      }
      o.content = ++contents_;
    }
  }
  ok = gl_ok() && ok;
  restore(saved);
  ++restores_;  // state_restores()
  if (!ok) {
    // What the source holds is not known.
    if (from != nullptr) memset(from->from_memory, 0, size_t(t.in_w / 8) * (t.in_h / 8));
    gl_failure_ = "the transfer's 2x2 pass failed in GL";
    return false;
  }
  if (o.input != down2_next_) o.input.swap(down2_next_);
  o.owed = true;
  o.made = ++copies_;
  *done = true;
  return true;
}

void Targets::down2_input(const pica::Transfer& t, uint32_t src, const Part* parts, int n,
                          std::vector<uint8_t>* input) const {
  input->clear();
  const auto add = [input](const void* p, size_t size) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    input->insert(input->end(), b, b + size);
  };
  for (int i = 0; i < n; ++i)
    if (copy_[parts[i].k].content == 0) return;
  add(&t.in_w, 4), add(&t.in_h, 4), add(&n, 4);
  for (int i = 0; i < n; ++i) {
    const Copy& c = copy_[parts[i].k];
    const uint32_t at[4] = {parts[i].x, parts[i].y, c.width, c.height};
    add(&c.content, 8), add(at, sizeof at);
  }
  const uint8_t* bytes = memory(src, uint32_t(uint64_t(t.in_w) * t.in_h * 4));
  for (uint32_t ty = 0; ty < t.in_h / 8; ++ty)
    for (uint32_t tx = 0; tx < t.in_w / 8; ++tx) {
      bool covered = false;
      for (int i = 0; i < n; ++i) {
        const Copy& c = copy_[parts[i].k];
        covered |= tx >= parts[i].x / 8 && tx < (parts[i].x + c.width) / 8 &&
                   ty >= parts[i].y / 8 && ty < (parts[i].y + c.height) / 8;
      }
      if (!covered) add(bytes + (size_t(ty) * (t.in_w / 8) + tx) * 256, 256);
    }
}

const char* Targets::source_refusal(uint32_t src, uint32_t width, uint32_t rows) const {
  const char* why = "no held colour buffer at the source";
  for (const Surface& u : surf_) {
    if (!u.held || u.depth || u.addr != src) continue;
    if (u.width != width) why = "the held source has another width";
    else if (u.height < rows) why = "the held source lacks rows";
    else if (u.aside) why = "the source is a set-aside copy";
    else if (u.changed) why = "the held source was drawn into since its flush";
    else if (!u.unwritten) why = "the held source was not flushed, or is in memory already";
  }
  return why;
}

bool Targets::transfer(const pica::Transfer& t, uint32_t src, uint32_t in_bytes, uint32_t dst,
                       uint32_t out_bytes, bool* done) {
  held();  // the pipeline's held draw first (before_gl)
  gl_failure_ = stop_case_ = nullptr;
  *done = false;
  declined_ = "";
  const bool half = (t.flags >> 24 & 3) == 1;
  const uint32_t out_w = half ? t.out_w / 2 : t.out_w;
  uint8_t* to = memory(dst, out_bytes);
  // The source: the colour buffer held at the source address, width and scale, flushed, not yet
  // in VRAM and not drawn into since, whose held rows contain all the input rows the transfer
  // reads: its first out_h (pica::display_transfer keeps those; out_h is in_h for every other
  // shape transfer_sizes() takes). Memory row r is GL row gh - 1 - r: the input's rows lie at the
  // top of the held texture in memory order. Once written back, VRAM is read as before; drawn
  // into since, the caller's sync() stops. A set-aside copy, a held surface that lacks some of
  // those rows or any other shape runs on the CPU.
  int i = 0;
  while (i < kSurfaces && !(surf_[i].held && !surf_[i].aside && !surf_[i].depth &&
                            surf_[i].unwritten && !surf_[i].changed && surf_[i].addr == src &&
                            surf_[i].width == t.in_w && surf_[i].height >= t.out_h))
    ++i;
  if (t.flags == 0x4400) {
    if (i < kSurfaces) {
      stop_case_ = "RGBA4 to RGBA4 from a colour buffer held in GL";
      return false;
    }
    return decline("RGBA4 transfers have no GL path");
  }
  if (t.flags == 0x02000020) {
    if (i < kSurfaces) {
      stop_case_ = "tiled to tiled RGBA8 2x2 downscale from a colour buffer held in GL";
      return false;
    }
    declined_ = "2x2 downscale not from held copies alone";
    who_ = "2x2 downscale in GL, copy slot reused";
    return transfer_downscale2(t, src, in_bytes, dst, out_bytes, done);
  }
  if (i == kSurfaces) return decline(source_refusal(src, t.in_w, t.out_h));
  if (to == nullptr || uint64_t(t.in_w) * t.in_h * 4 != in_bytes ||
      uint64_t(out_w) * t.out_h * 3 != out_bytes)
    return decline("not a tiled RGBA8 to linear RGB8 shape");
  // The output is held at the source's scale. With the 2x1 downscale from a source held at
  // another scale along x than along y (a pair twice a screen's width, e.g. the top's 480x400 at
  // 4/5 x 8/5), the output is held at twice the source's x scale instead (8/5 x 8/5), each output
  // texel the source texel of its place: GL pixel o of the output holds 1x output pixel
  // (o + 0.5) 5 / 8, which is 1x source column (o + 0.5) 5 / 4, the one source GL pixel o holds -
  // also for a cropped output.
  Scale scale = surf_[i].scale;
  bool gl_half = half;
  if (half && uint64_t(scale.xn) * scale.yd != uint64_t(scale.yn) * scale.xd) {
    scale.xn *= 2;
    gl_half = false;
  }
  const uint32_t gw = uint32_t(scaled_x(int32_t(out_w), scale)), gh = uint32_t(scaled_y(int32_t(t.out_h), scale));
  // Nothing else held in GL shares a byte with the input rows read, and no held buffer with the
  // destination: then the source's bytes are the flushed ones, and the destination is memory
  // or an output (sync() below) alone. Otherwise the caller syncs and runs it from memory.
  const uint32_t read = t.in_w * t.out_h * 4;
  for (int j = 0; j < kSurfaces; ++j) {
    const Surface& u = surf_[j];
    if (!u.held) continue;
    const uint64_t bytes = uint64_t(u.width) * u.height * 4;
    if (j != i && u.unwritten && overlap(src, read, u.addr, bytes))
      return decline("another held buffer owes bytes of the source");
    if (overlap(dst, out_bytes, u.addr, bytes))
      return decline("a held buffer shares bytes with the destination");
  }
  for (const Output& o : output_)
    if (o.owed && overlap(src, read, o.addr, o.bytes))
      return decline("a held transfer output shares bytes with the source");
  for (const Copy& c : copy_)
    if (c.owed && overlap(src, read, c.addr, c.bytes))
      return decline("a held copy shares bytes with the source");
  if (!passes() ||
      (asked_by("transfer in GL, destination"), !sync_held(dst, out_bytes, true, nullptr, nullptr)))
    return false;
  profile::Scope scope(profile::kTransfer);
  // The output's texture: the one this destination had, else one not owed, else the one made
  // longest ago, written to memory first.
  int k = 0;
  while (k < kOutputs && !(output_[k].texture != 0 && output_[k].addr == dst &&
                           output_[k].width == out_w && output_[k].rows == t.out_h &&
                           output_[k].gw == gw && output_[k].gh == gh))
    ++k;
  if (k == kOutputs) {
    k = 0;
    for (int j = 0; j < kOutputs; ++j) {
      if (!output_[j].owed) {
        k = j;
        break;
      }
      if (output_[j].made < output_[k].made) k = j;
    }
    who_ = "transfer, output slot reused";
    if (output_[k].owed && !write_output(output_[k])) return false;
  }
  Output& o = output_[k];
  Saved saved;
  save(&saved);  // leaves unit kPackUnit active
  if (o.texture == 0) {
    glGenTextures(1, &o.texture);
    glGenFramebuffers(1, &o.fbo);
  }
  if (o.addr != dst || o.width != out_w || o.rows != t.out_h || o.gw != gw || o.gh != gh) {
    colour_target(o.texture, o.fbo, gw, gh);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    o.addr = dst, o.width = out_w, o.rows = t.out_h, o.bytes = out_bytes, o.gw = gw, o.gh = gh;
    o.content = 0;
  }
  o.scale = scale;
  // A source that lacks input rows the transfer does not read: before it ran here, the source was
  // read back at 1x and the CPU made the output from those bytes. The write-out gives the same.
  o.mirrored = surf_[i].height < t.in_h;
  if (!realize(surf_[i])) return false;
  // The same buffer, unchanged, through the same transfer: the second eye's output is the
  // first's where draw-once draws it only once. A texture that holds it stays, one that another
  // output holds is copied, and only else is the pass made: one of the 2 such passes a picture of
  // a recorded play's top screen falls away (#277).
  const uint64_t content = surf_[i].content;
  const Output* same = nullptr;
  for (const Output& other : output_)
    if (other.content == content && other.flags == t.flags && other.width == out_w &&
        other.rows == t.out_h && other.gw == gw && other.gh == gh)
      same = &other;
  bool ok = true;
  if (o.content != content || o.flags != t.flags) {
    o.content = 0;  // not known while it is written
    if (same != nullptr) {
      glcompat::copy_image_sub_data(same->texture, GL_TEXTURE_2D, 0, 0, 0, 0, o.texture,
                                    GL_TEXTURE_2D, 0, 0, 0, 0, GLsizei(gw), GLsizei(gh), 1);
      profile::record(profile::kGlCopies, "transfer from another %ux%u", gw, gh);
    } else {
      if (profile::on) ++profile::gl_transfer_passes;
      glBindFramebuffer(GL_FRAMEBUFFER, o.fbo);
      ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
      glViewport(0, 0, GLsizei(gw), GLsizei(gh));
      pass_state(pack_vao_, surf_[i].texture);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      const GLuint program = gl_half ? transfer_program_ : transfer_copy_program_;
      glUseProgram(program);
      glUniform1i(glGetUniformLocation(program, "transfer_in"), GLint(kPackUnit));
      if (gl_half) glUniform1i(glGetUniformLocation(program, "transfer_half"), 1);
      glUniform1i(glGetUniformLocation(program, "transfer_rows"), GLint(surf_[i].gh));
      // The pass writes every pixel of the output (the viewport is the whole texture, no scissor, no
      // blend, all channels: pass_state and the mask above), so what the texture held is cleared
      // first; the picture is the same with and without the clear. glClearBufferfv leaves the clear
      // colour's state alone.
      // ASSUMPTION: without the clear a tile-based driver loads the texture's old picture into each
      // tile before the draw, a second fetch per pixel that the clear avoids; flips if a render on
      // the target devices shows no difference with the clear taken out.
      const GLfloat none[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      if (ok) glClearBufferfv(GL_COLOR, 0, none);
      if (ok) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
  }
  ok = gl_ok() && ok;
  restore(saved);
  ++restores_;  // state_restores()
  if (!ok) {
    gl_failure_ = "the transfer's pass failed in GL";
    return false;
  }
  o.content = content, o.flags = t.flags;
  o.owed = true;
  o.made = ++transfers_;
  *done = true;
  return true;
}

// The output's bytes to memory (B, G, R per pixel, rows one after the other: transfer.h).
bool Targets::write_output(Output& o) {
  uint8_t* to = memory(o.addr, o.bytes);
  uint32_t* linear = static_cast<uint32_t*>(malloc(size_t(o.width) * o.rows * 4));
  if (to == nullptr || linear == nullptr) {
    free(linear);
    gl_failure_ = "out of memory for the transfer's read-back";
    return false;
  }
  profile::gpu_wait();
  profile::record(profile::kReadBacks, "output %ux%u: %s", o.width, o.rows, who_);
  bool ok;
  if (o.scale.one()) {
    GLint read = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, o.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    {
      profile::Scope scope(profile::kReadColour);
      glReadPixels(0, 0, GLsizei(o.width), GLsizei(o.rows), GL_RGBA, GL_UNSIGNED_BYTE, linear);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
    ok = gl_ok();
  } else {  // held at a scale: reduced to 1x on the GPU first
    profile::Scope scope(profile::kReadColour);
    ok = read_colour(o.texture, o.width, o.rows, o.scale, linear, 0, o.mirrored);
  }
  if (ok) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(linear);
    for (size_t n = 0; n < size_t(o.width) * o.rows; ++n, p += 4)
      to[3 * n] = p[2], to[3 * n + 1] = p[1], to[3 * n + 2] = p[0];
    forget_source(o.addr, o.bytes);
  }
  free(linear);
  if (watcher_ != nullptr && ok) watcher_->written(o.addr, o.bytes);
  if (!ok) {
    gl_failure_ = "glReadPixels of the transfer's output failed";
    return false;
  }
  o.owed = false;
  return true;
}

uint32_t Targets::screen_texture(uint32_t addr, uint32_t rows, int screen, uint32_t* gl_w,
                                 uint32_t* gl_h) {
  held();  // the pipeline's held draw first (before_gl)
  gl_failure_ = stop_case_ = nullptr;
  const uint32_t bytes = rows * 240 * 3;
  for (const Output& o : output_)
    if (o.owed && o.addr == addr && o.bytes == bytes && o.width == 240 && o.rows == rows) {
      if (gl_w != nullptr) *gl_w = o.gw;
      if (gl_h != nullptr) *gl_h = o.gh;
      return o.texture;
    }
  const uint8_t* from = memory(addr, bytes);
  if (screen < 0 || screen > 1 || from == nullptr) return 0;
  if (profile::on) {
    const char* why = "no transfer output held there";
    for (const Output& o : output_)
      if (o.addr == addr && o.bytes == bytes)
        why = o.owed ? "the output there has another shape" : "the output there was written to memory";
    profile::record(profile::kScreenLoads, "240x%u: %s", rows, why);
  }
  asked_by("screen load");
  if (!sync(addr, bytes, false)) return 0;
  // Loaded from memory: at the scale of a pair of the screen's size (scale_of()), up nearest
  // (upscale()), so that a screen is always presented at one size.
  const Scale scale = scale_of(240, rows);
  const uint32_t gw = 240 * scale.xn / scale.xd, gh = rows * scale.yn / scale.yd;
  uint32_t* rgba = static_cast<uint32_t*>(malloc(size_t(bytes) / 3 * 4));
  uint32_t* big = scale.one() ? rgba : static_cast<uint32_t*>(malloc(size_t(gw) * gh * 4));
  if (rgba == nullptr || big == nullptr) {
    free(rgba);
    if (big != rgba) free(big);
    gl_failure_ = "out of memory for a screen";
    return 0;
  }
  uint8_t* p = reinterpret_cast<uint8_t*>(rgba);
  for (size_t n = 0; n < size_t(bytes) / 3; ++n)
    p[4 * n] = from[3 * n + 2], p[4 * n + 1] = from[3 * n + 1], p[4 * n + 2] = from[3 * n],
          p[4 * n + 3] = 255;
  if (big != rgba) upscale(rgba, 240, big, gw, gh, scale);
  if (screen_[0] == 0) glGenTextures(2, screen_);
  GLint before = 0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &before);
  glBindTexture(GL_TEXTURE_2D, screen_[screen]);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLsizei(gw), GLsizei(gh), 0, GL_RGBA, GL_UNSIGNED_BYTE, big);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindTexture(GL_TEXTURE_2D, GLuint(before));
  if (big != rgba) free(big);
  free(rgba);
  if (gl_w != nullptr) *gl_w = gw;
  if (gl_h != nullptr) *gl_h = gh;
  if (gl_ok()) return screen_[screen];
  gl_failure_ = "loading a screen into GL failed";
  return 0;
}

bool Targets::finish() {
  held();  // the pipeline's held draw first (before_gl)
  gl_failure_ = stop_case_ = nullptr;
  // A buffer flushed and drawn into since: its flushed bytes are no longer held, so it is not
  // written; the rest is, and the end names the case.
  bool after = false;
  who_ = "end of the replay";
  for (Surface& u : surf_) {
    const bool skip = after_flush(u);
    after |= skip;
    if (skip) u.unwritten = false;
    const bool ok = write_back(u);
    u.unwritten |= skip;
    if (!ok) return false;
  }
  for (Output& o : output_)
    if (o.owed && !write_output(o)) return false;
  for (Copy& c : copy_)
    if (c.owed && !write_copy(c)) return false;
  if (after) stop_case_ = "the end of the replay after draws that follow a FLUSH";
  return !after;
}

const char* Targets::save_refusal() const {
  for (int depth = 0; depth < 2; ++depth)
    for (const Surface& u : surf_)
      if (u.held && u.changed && u.depth == (depth == 1))
        return depth == 0 ? "a colour buffer drawn into since the last FRAMEBUFFER_FLUSH"
                          : "a depth buffer drawn into since the last FRAMEBUFFER_FLUSH";
  return nullptr;
}

// Reads the buffers that owe VRAM bytes back and writes them in tiles (colour by glReadPixels;
// depth and stencil through read_depth_stencil(), the same on host and device). The buffers
// themselves are read: every caller has made sure that no draw followed the flush in a buffer
// that owes bytes (after_flush()), so they hold what the flush left.
bool Targets::realize(Surface& u, uint32_t in) {
  if (!u.due) return true;
  u.due = false;
  const uint64_t content = u.content;  // the texels it has stood for since
  const bool ok = u.depth ? clear_depth(u, u.value, in != 0, in)
                          : clear_colour(u, u.value, in != 0, in);
  u.content = content;
  return ok;
}

bool Targets::clear_colour(Surface& u, uint32_t rgba, bool loading, uint32_t in, uint32_t y,
                           uint32_t rows) {
  if (in == 0 && profile::on) ++profile::gl_own_clears;
  const GLenum at = loading ? GL_DRAW_FRAMEBUFFER : GL_FRAMEBUFFER;
  if (read_fbo_ == 0) glGenFramebuffers(1, &read_fbo_);
  Saved saved;
  save(&saved);
  glBindFramebuffer(at, in != 0 ? in : read_fbo_);
  if (in == 0) glFramebufferTexture2D(at, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, u.texture, 0);
  if (rows != 0) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, GLint(y), GLsizei(u.gw), GLsizei(rows));
  } else {
    glDisable(GL_SCISSOR_TEST);
  }
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  // k / 255 is converted to the 8-bit value k exactly (round to nearest).
  const GLfloat c[4] = {GLfloat(rgba & 0xFF) / 255.0f, GLfloat(rgba >> 8 & 0xFF) / 255.0f,
                        GLfloat(rgba >> 16 & 0xFF) / 255.0f, GLfloat(rgba >> 24) / 255.0f};
  glClearBufferfv(GL_COLOR, 0, c);
  const bool ok = loading || gl_ok();
  restore(saved);
  ++restores_;  // state_restores()
  u.one_value = ok, u.value = rgba;
  u.content = ++contents_;
  if (!ok) gl_failure_ = "clearing a colour buffer for a fill failed in GL";
  return ok;
}

// The VRAM word `word` holds depth in bits 0-23 and stencil in 24-31 (copy(), to_gl()).
bool Targets::clear_depth(Surface& u, uint32_t word, bool loading, uint32_t in, uint32_t y,
                          uint32_t rows) {
  if (in == 0 && profile::on) ++profile::gl_own_clears;
  const GLenum at = loading ? GL_DRAW_FRAMEBUFFER : GL_FRAMEBUFFER;
  if (read_fbo_ == 0) glGenFramebuffers(1, &read_fbo_);
  Saved saved;
  save(&saved);
  GLboolean depth_mask = GL_TRUE;
  GLint stencil_mask = 0xFF;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
  glGetIntegerv(GL_STENCIL_WRITEMASK, &stencil_mask);
  glBindFramebuffer(at, in != 0 ? in : read_fbo_);
  if (in == 0) {
    glFramebufferTexture2D(at, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(at, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, u.texture, 0);
  }
  if (rows != 0) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, GLint(y), GLsizei(u.gw), GLsizei(rows));
  } else {
    glDisable(GL_SCISSOR_TEST);
  }
  glDepthMask(GL_TRUE);
  glStencilMask(0xFF);
  glClearBufferfi(GL_DEPTH_STENCIL, 0, (word & 0xFFFFFF) == 0 ? 0.0f : 1.0f, GLint(word >> 24));
  bool ok = loading || gl_ok();
  // write_back() reads colour from this framebuffer object: no depth attachment left behind.
  if (in == 0) glFramebufferTexture2D(at, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
  glDepthMask(depth_mask);
  glStencilMask(GLuint(stencil_mask));
  restore(saved);
  ++restores_;  // state_restores()
  ok = loading || (gl_ok() && ok);
  u.one_value = ok, u.value = word;
  u.stencil = ok && (rows == 0 || u.stencil == int(word >> 24)) ? int(word >> 24) : -1;
  u.content = ++contents_;
  if (!ok) gl_failure_ = "clearing a depth buffer for a fill failed in GL";
  return ok;
}

bool Targets::write_back(Surface& u) {
  if (!u.unwritten) return true;
  if (after_flush(u)) {  // a caller's mistake
    gl_failure_ = "a write-back met draws after a FLUSH (targets.cpp)";
    return false;
  }
  if (!realize(u)) return false;
  uint32_t* linear = static_cast<uint32_t*>(malloc(size_t(u.width) * u.height * 4));
  if (linear == nullptr) {
    gl_failure_ = "out of memory for the read-back";
    return false;
  }
  profile::gpu_wait();
  profile::record(profile::kReadBacks, "%s %ux%u: %s", u.depth ? "depth" : "colour", u.width,
                  u.height, who_);
  GLint draw = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  bool ok = true;
  if (!u.depth) {
    {
      profile::Scope read(profile::kReadColour);
      // At a scale the buffer is reduced to 1x on the GPU first (read_colour()).
      if (u.scale.one()) {
        if (read_fbo_ == 0) glGenFramebuffers(1, &read_fbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, read_fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, u.texture, 0);
        glReadPixels(0, 0, GLsizei(u.width), GLsizei(u.height), GL_RGBA, GL_UNSIGNED_BYTE, linear);
        ok = gl_ok();
        if (!ok) gl_failure_ = "glReadPixels of the colour buffer failed";
      } else {
        ok = read_colour(u.texture, u.width, u.height, u.scale, linear);
      }
    }
    profile::Scope detile(profile::kDetileColour);
    if (ok) copy(vram_ + (u.addr - pica::kVramPhysical), linear, u.width, u.height, true, true);
  } else {
    // Once, before the first depth read-back: the conversion that gives a sample back exactly.
    if (depth_model_ < 0) ok = depth_model();
    if (ok) {
      profile::Scope pass(profile::kDepthPass);
      ok = read_depth_stencil(u.texture, u.width, u.height, u.scale, linear);
    }
    profile::Scope detile(profile::kDetileDepth);
    if (ok) copy(vram_ + (u.addr - pica::kVramPhysical), linear, u.width, u.height, false, true);
  }
  free(linear);
  // The framebuffer bound before: the draw's (sync() from a draw's setup), or one bind() sets.
  glBindFramebuffer(GL_FRAMEBUFFER, GLuint(draw));
  // What was written is what the watcher must forget, also when GL failed half way.
  forget_source(u.addr, u.width * u.height * 4);
  if (watcher_ != nullptr) watcher_->written(u.addr, u.width * u.height * 4);
  if (ok) u.unwritten = false;
  return ok;
}

}  // namespace targets
