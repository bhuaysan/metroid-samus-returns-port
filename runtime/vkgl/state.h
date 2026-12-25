// The GL objects and the context's state (docs/vulkan.md). Buffers, textures and the rest of what
// draws are used by the thread that draws; shaders and programs may be made by a second thread
// with a context of its own, so the tables of names lock for a change and are read without.
#pragma once

#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "shader.h"
#include "vk.h"

namespace vkgl {

constexpr uint32_t kUnits = 16, kAttribs = 16, kBindings = 8, kColours = 2;

template <class T>
class Table {
 public:
  T* get(uint32_t name) const {
    if (name == 0 || name >= kPages * kPage) return nullptr;
    const Page* p = pages_[name / kPage].load(std::memory_order_acquire);
    return p == nullptr ? nullptr : p->at[name % kPage].load(std::memory_order_acquire);
  }
  // Names are never used again.
  uint32_t add(T* object) {
    std::lock_guard<std::mutex> lock(mu_);
    const uint32_t name = ++last_;
    if (name >= kPages * kPage) stop("glGen", "out of names");
    Page* p = pages_[name / kPage].load(std::memory_order_relaxed);
    if (p == nullptr) {
      p = new Page();
      pages_[name / kPage].store(p, std::memory_order_release);
    }
    p->at[name % kPage].store(object, std::memory_order_release);
    return name;
  }
  void remove(uint32_t name) {
    std::lock_guard<std::mutex> lock(mu_);
    if (name == 0 || name > last_) return;
    pages_[name / kPage].load(std::memory_order_relaxed)->at[name % kPage].store(nullptr);
  }
  uint32_t last() const { return last_; }

 private:
  static constexpr uint32_t kPage = 1024, kPages = 1024;
  struct Page {
    std::atomic<T*> at[kPage];
  };
  std::atomic<Page*> pages_[kPages] = {};
  std::mutex mu_;
  uint32_t last_ = 0;
};

// --- buffers and vertex arrays -------------------------------------------------------------------

// A buffer object's data store: one Vulkan buffer, mapped for good, with kUniformRange bytes past
// its end so that a uniform range bound at any offset of it lies inside.
struct Store {
  Buf buf;
  VkDeviceSize size;   // GL's
  uint64_t used;       // the serial of the last submission that reads it
};
struct Buffer {
  Store* store = nullptr;
  bool mapped = false;
};

struct Attrib {
  bool enabled = false;
  GLint size = 4;
  GLenum type = GL_FLOAT;
  bool normalized = false;
  GLsizei stride = 0;
  uintptr_t offset = 0;
  GLuint buffer = 0;
};
struct VertexArray {
  Attrib attrib[kAttribs];
  GLuint elements = 0;
};

// --- textures, samplers, framebuffers ------------------------------------------------------------

struct SamplerState {
  GLenum min = GL_NEAREST_MIPMAP_LINEAR, mag = GL_LINEAR, wrap_s = GL_REPEAT, wrap_t = GL_REPEAT;
  float min_lod = -1000.0f, max_lod = 1000.0f;
  float border[4] = {0, 0, 0, 0};
  GLenum compare_mode = GL_NONE;
};
struct SamplerObject {
  SamplerState state;
  VkSampler made[2] = {};  // for a texture with mipmaps, and without
};

struct Texture {
  Image* image = nullptr;
  GLenum internal = 0;
  bool immutable = false;
  SamplerState own;
  VkSampler made[2] = {};  // of `own`
  GLint max_level = 1000;
  GLenum depth_mode = GL_DEPTH_COMPONENT;
};
struct Renderbuffer {
  Image* image = nullptr;
};

struct Attachment {
  GLenum kind = GL_NONE;  // GL_TEXTURE, GL_RENDERBUFFER
  GLuint name = 0;
  uint32_t level = 0;
};
struct Framebuffer {
  Attachment colour[kColours], depth;
  GLenum draw[kColours] = {GL_COLOR_ATTACHMENT0, GL_NONE};
  GLenum read = GL_COLOR_ATTACHMENT0;
};

// --- shaders and programs ------------------------------------------------------------------------

struct Shader {
  GLenum type;
  std::string source, log;
  Module module;
  bool compiled = false, deleted = false;
  uint32_t attached = 0;
};

// One stage of a linked program: the module and the CPU's copy of its block of loose uniforms.
struct StageData {
  bool present = false;
  Module module;
  VkShaderModule handle = VK_NULL_HANDLE;  // made at the first draw
  std::vector<uint8_t> shadow;
  bool dirty = true;
  uint64_t epoch = 0;   // the uniform ring's when the block was written
  uint32_t offset = 0;  // where it was written
};

// What a location of a program names: an element of a uniform, in either stage or both.
struct Location {
  int32_t at[2];  // the byte offset in the vertex and fragment block, or -1
  uint32_t type, stride, left;  // `left`: elements from this one to the array's end
  int32_t sampler;              // the sampler's binding, or -1
};
struct Name {
  std::string name;
  int32_t location;
  uint32_t count;
  bool array;
};

struct Program {
  uint64_t id;
  bool separable = false, retrievable = false, linked = false, deleted = false;
  bool drawn = false;  // the draws keep something of it (forget_program)
  uint32_t refs = 0;  // the contexts that use it and the pipeline objects that hold it
  GLuint name = 0;
  std::vector<GLuint> attached;
  std::vector<std::pair<std::string, uint32_t>> bound;  // glBindAttribLocation
  std::vector<std::string> varyings;                    // of the transform feedback
  std::vector<uint32_t> capture;                        // the vertex SPIR-V that records them
  uint32_t capture_stride = 0;
  std::string log;
  StageData stage[2];  // vertex, fragment
  std::vector<Location> locations;
  std::vector<Name> names;
  GLint unit[kMaxSamplers] = {};  // the texture unit each sampler names
  std::vector<uint32_t> binary;   // of glGetProgramBinary, made when asked
  std::vector<uint8_t> binary_bytes;
};

struct ProgramPipeline {
  GLuint stage[2] = {0, 0};
  bool validated = false;
  std::string log;
  GLuint name = 0;
};

struct Query {
  uint64_t result = 0;
  uint32_t open = 0;   // Vulkan queries of it not yet read
  uint64_t serial = 0;  // the last submission that counts for it
  bool active = false;
  bool timer = false;  // of GL_TIME_ELAPSED: `pair` (vk.h time_begin)
  uint32_t pair = 0;
};

// --- the context ---------------------------------------------------------------------------------

struct Blend {
  GLenum src_rgb = GL_ONE, dst_rgb = GL_ZERO, src_a = GL_ONE, dst_a = GL_ZERO;
  GLenum eq_rgb = GL_FUNC_ADD, eq_a = GL_FUNC_ADD;
};

enum Cap : uint32_t {
  kCapBlend,
  kCapCull,
  kCapDepth,
  kCapStencil,
  kCapScissor,
  kCapDiscard,
  kCapDither,
  kCapPolygonOffset,
  kCapCoverage,
  kCaps
};

struct Pixels {
  GLint alignment = 4, row_length = 0, skip_rows = 0, skip_pixels = 0;
};

struct Range {
  GLuint buffer = 0;
  GLintptr offset = 0;
  GLsizeiptr size = 0;  // 0: the whole buffer
};

// What all contexts share (one group per process).
struct Objects {
  Table<Buffer> buffers;
  Table<Texture> textures;
  Table<SamplerObject> samplers;
  Table<Renderbuffer> renderbuffers;
  Table<Framebuffer> framebuffers;
  Table<VertexArray> arrays;
  Table<Shader> shaders;
  Table<Program> programs;
  Table<ProgramPipeline> pipelines;
  Table<Query> queries;
  std::mutex program_mu;  // the programs' and shaders' reference counts
};
extern Objects objects;

struct Window;

struct Context {
  // The window surface that is current, and framebuffer 0: its image, GL_BACK.
  Window* window = nullptr;
  Framebuffer window_fb;
  GLenum error = GL_NO_ERROR;
  bool cap[kCaps] = {false, false, false, false, false, false, true, false, false};
  bool blend_on[kColours] = {false, false};
  bool mask[kColours][4] = {{true, true, true, true}, {true, true, true, true}};
  Blend blend;
  float blend_colour[4] = {0, 0, 0, 0};
  GLenum depth_func = GL_LESS;
  bool depth_mask = true;
  GLuint stencil_mask = 0xFFFFFFFF;
  // glStencilFunc and glStencilOp, both faces the same.
  GLenum stencil_func = GL_ALWAYS, stencil_fail = GL_KEEP, stencil_zfail = GL_KEEP,
         stencil_zpass = GL_KEEP;
  GLint stencil_ref = 0;
  GLuint stencil_value_mask = 0xFFFFFFFF;
  GLenum cull_face = GL_BACK, front_face = GL_CCW;
  GLint viewport[4] = {0, 0, 0, 0}, scissor[4] = {0, 0, 0, 0};
  float clear_colour[4] = {0, 0, 0, 0}, clear_depth = 1.0f;
  GLint clear_stencil = 0;
  Pixels pack, unpack;

  GLuint array_buffer = 0, uniform_buffer = 0, tf_buffer = 0, unpack_buffer = 0;
  Range ubo[kBindings], tf[1];
  GLuint vao = 0;
  VertexArray default_vao;
  float attrib[kAttribs][4];
  uint32_t active_unit = 0;
  GLuint texture[kUnits] = {}, sampler[kUnits] = {};
  GLuint renderbuffer = 0, draw_fbo = 0, read_fbo = 0;
  GLuint program = 0, pipeline = 0;
  Program* program_held = nullptr;  // the reference behind `program`

  GLuint query = 0, time_query = 0;
  bool tf_active = false;
  uint32_t tf_offset = 0;

  Context() {
    window_fb.colour[0].kind = GL_BACK;
    window_fb.draw[0] = window_fb.read = GL_BACK;
    for (auto& a : attrib) a[0] = a[1] = a[2] = 0, a[3] = 1;
  }
  void set_error(GLenum e) {
    if (error == GL_NO_ERROR) error = e;
  }
};

extern thread_local Context* t_context;
inline Context& context(const char* call) {
  if (t_context == nullptr) stop(call, "with no current context");
  return *t_context;
}
#define VKGL_CTX() ::vkgl::Context& ctx = ::vkgl::context(__func__)

inline VertexArray& vertex_array(Context& ctx) {
  if (ctx.vao == 0) return ctx.default_vao;
  VertexArray* v = objects.arrays.get(ctx.vao);
  if (v == nullptr) stop("glBindVertexArray", "a vertex array that is gone is bound");
  return *v;
}

// --- shared between the parts --------------------------------------------------------------------

// gl_buffer.cpp
Buffer* bound_buffer(Context& ctx, GLenum target, const char* call);
void destroy_store(Store* s);
// gl_texture.cpp
Texture* texture_of(Context& ctx, const char* call);
VkSampler sampler_for(const SamplerState& s, bool mipmapped, VkSampler made[2], const char* call);
// gl_framebuffer.cpp
struct Target {  // the images a framebuffer draws into, by its draw buffers
  Image* colour[kColours] = {};
  Image* depth = nullptr;
  VkImageView colour_view[kColours] = {}, depth_view = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0, colours = 0;
  bool flip = false;  // a window's image: rows top down, GL's row 0 the last
  bool depth_idle = false;  // the draw neither tests nor writes the depth image
};
Framebuffer* framebuffer_of(GLuint name, const char* call);
Image* attachment_image(const Attachment& a);
bool resolve_target(const Framebuffer& f, Target* t);
// Makes the pass of `t` the current one and begins it if it has not begun.
void begin_pass(const Target& t);
bool pass_uses(const Image* im);
bool pass_running();
void pass_detach();
// Before anything is recorded into cmd() outside a pass: ends the running pass, and the one set
// aside, whose later draws would else run before what is recorded now. A clear waiting for a pass
// not yet begun stays that pass's start.
void leave_passes();
// Before a draw into `t` records anything: hands the work over when enough has gathered and the
// pass changes.
void maybe_submit(const Target& t);
// Marks the target of a draw that neither tests nor writes its depth image: a pass that begins
// with one leaves the image in memory (no load, no store), and is begun again for a draw or a
// clear that needs it.
void mark_depth_idle(const Context& ctx, Target* t);
// Ends the pass if it, or its pending clears, touch `im`.
void flush_image(const Image* im);
// gl_program.cpp
void program_release(Program* p);
// gl_draw.cpp
void query_pass_begin();
void query_pass_end();
// What the draws keep of a program, or of an image, that is gone.
void forget_program(uint64_t id);
void forget_image(uint64_t id);

}  // namespace vkgl
