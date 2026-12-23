// The replay's renderer (pipeline.h).
#include "pipeline.h"

#include <GLES3/gl32.h>
#include "glcompat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <optional>

#include "profile.h"

namespace pipeline {

uint32_t levers = 0;

namespace {

// The vertex attribute types ("0 = Byte, 1 = Unsigned byte, 2 = Short, 3 = Float",
// GPUREG_ATTRIBBUFFERS_FORMAT_LOW,
// https://www.3dbrew.org/wiki/GPU/Internal_Registers, listed in docs/reference/SOURCES.md) as GL
// types, passed to the shader as integers converted to float, not normalized.
constexpr GLenum kTypes[4] = {GL_BYTE, GL_UNSIGNED_BYTE, GL_SHORT, GL_FLOAT};
// DEPTH_COLOR_MASK's depth functions: "0 Never, 1 Always, 2 Equal, 3 Not equal, 4 Less than,
// 5 Less than or equal, 6 Greater than, 7 Greater than or equal",
// https://www.3dbrew.org/wiki/GPU/Internal_Registers.
constexpr GLenum kDepthFuncs[8] = {GL_NEVER, GL_ALWAYS, GL_EQUAL,   GL_NOTEQUAL,
                                   GL_LESS,  GL_LEQUAL, GL_GREATER, GL_GEQUAL};
// BLEND_FUNC's function values 0-13 in the page's order ("0 Zero, 1 One, 2 Source color, ...,
// 13 One minus constant alpha", https://www.3dbrew.org/wiki/GPU/Internal_Registers) as GL's
// factors of the same names
// (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glBlendFuncSeparate.xhtml); 14 and
// 15 stop in pica::fragment_config().
constexpr GLenum kBlendFactors[14] = {
    GL_ZERO,           GL_ONE,         GL_SRC_COLOR,      GL_ONE_MINUS_SRC_COLOR,
    GL_DST_COLOR,      GL_ONE_MINUS_DST_COLOR,            GL_SRC_ALPHA,
    GL_ONE_MINUS_SRC_ALPHA,            GL_DST_ALPHA,      GL_ONE_MINUS_DST_ALPHA,
    GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR,       GL_CONSTANT_ALPHA,
    GL_ONE_MINUS_CONSTANT_ALPHA};
// BLEND_FUNC's equation values 0-4 in the page's order ("0 Add, 1 Subtract, 2 Reverse subtract,
// 3 Minimum, 4 Maximum", https://www.3dbrew.org/wiki/GPU/Internal_Registers) as GL's equations
// of the same names; pica::fragment_config() stops at 5-7, and at 3 and 4 unless the factors are
// One, One. The function and equation names are those of glBlendFuncSeparate and
// glBlendEquationSeparate.
constexpr GLenum kBlendEquations[5] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT,
                                       GL_MIN, GL_MAX};

// Each uniform a draw sets, in Pipeline::Uniform's order - its name in the shaders (vshader.cpp,
// combiner.cpp, texunit.cpp, fog.cpp), its GL type and count, the way vshader::set_uniforms,
// fshader::set_uniforms, set_fog_uniforms and textures::set_uniforms send it.
enum Kind : uint8_t { kVec4, kInt, kVec2, kFloat, kFloats };
struct UniformInfo {
  const char* name;
  Kind kind;
  uint32_t count;  // vec4s, floats or 1
};
constexpr UniformInfo kUniformInfo[] = {
    {"c", kVec4, pica::kFloatUniforms},      {"pica_b", kInt, 1},
    {"pica_depth", kVec2, 1},                {"pica_const", kVec4, 6},
    {"pica_sampler0", kInt, 1},              {"pica_sampler1", kInt, 1},
    {"pica_sampler2", kInt, 1},              {"pica_bias", kFloats, 3},
    {"pica_border", kVec4, 3},               {"pica_border_axes", kInt, 1},
    {"pica_fog_colour", kVec4, 1},           {"pica_fog_lut", kVec4, pica::kFogEntries / 2},
    {"pica_alpha_ref", kFloat, 1},           {"pica_tag_value", kFloat, 1},
    {"pica_tag_map", kInt, 1},               {"pica_buffer", kVec4, 1},
    {"pica_lit", kVec4, 1},                  {"pica_light", kVec4, 2 * pica::kMaxLights},
    {"pica_spec", kVec4, 2 * pica::kMaxLights}, {"pica_lut_d0", kVec4, 64},
    {"pica_lut_fr", kVec4, 64},              {"pica_atten", kVec4, 2 * pica::kMaxLights},
    {"pica_lut_da", kVec4, 64}};
constexpr int kUniformCount = int(sizeof kUniformInfo / sizeof *kUniformInfo);
constexpr uint32_t bytes_of(const UniformInfo& u) {
  return u.kind == kVec4 ? 16 * u.count : u.kind == kVec2 ? 8 : 4 * u.count;
}
// Each uniform's offset in Sent::last, and the bytes of all of them.
struct Offsets {
  uint32_t at[kUniformCount + 1];
  constexpr Offsets() : at() {
    for (int u = 0; u < kUniformCount; ++u) at[u + 1] = at[u] + bytes_of(kUniformInfo[u]);
  }
};
constexpr Offsets kUniformAt;

// Uniform values sent so far (Pipeline::set is static), for profile::changes.
uint32_t g_uniform_sends = 0;

}  // namespace

Pipeline::Sent& Pipeline::sent(uint32_t program) {
  static_assert(kUniformCount == kUniforms);
  static_assert(kUniformCount == profile::DrawChanges::kUniformSlots);
  if (program >= sent_cap_) {
    const uint32_t cap = program + 64;
    sent_ = static_cast<Sent**>(realloc(sent_, cap * sizeof *sent_));
    if (sent_ == nullptr) abort();
    for (uint32_t i = sent_cap_; i < cap; ++i) sent_[i] = nullptr;
    sent_cap_ = cap;
  }
  if (sent_[program] == nullptr) {
    Sent* s = static_cast<Sent*>(calloc(1, sizeof(Sent)));
    if (s == nullptr) abort();
    s->last = static_cast<uint8_t*>(malloc(kUniformAt.at[kUniforms]));
    if (s->last == nullptr) abort();
    s->program = program;
    // glGetUniformLocation returns -1 for a name that is not an active uniform
    // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glGetUniformLocation.xhtml,
    // listed in docs/reference/SOURCES.md).
    for (int u = 0; u < kUniforms; ++u)
      s->loc[u] = glGetUniformLocation(program, kUniformInfo[u].name);
    sent_[program] = s;
  }
  return *sent_[program];
}

void Pipeline::set(Sent& s, Uniform u, const void* value, calls::Log& log) {
  if (s.loc[u] < 0) return;  // not in this program: glProgramUniform at -1 does nothing
  const UniformInfo& i = kUniformInfo[u];
  uint8_t* last = s.last + kUniformAt.at[u];
  const uint32_t bytes = bytes_of(i);
  if (s.have[u] && memcmp(last, value, bytes) == 0) return;
  ++g_uniform_sends;
  if (profile::on) {
    profile::DrawChanges& pc = profile::changes;
    ++pc.sends[u];
    if (u == kUC && s.have[u]) {
      uint32_t first = i.count, end = 0;
      for (uint32_t k = 0; k < i.count; ++k)
        if (memcmp(last + 16 * k, static_cast<const uint8_t*>(value) + 16 * k, 16) != 0) {
          if (first == i.count) first = k;
          end = k + 1;
          ++pc.c_vec4;
        }
      pc.c_span += end - first;
    } else if (u == kUC) {
      pc.c_vec4 += i.count, pc.c_span += i.count;
    }
  }
  memcpy(last, value, bytes);
  s.have[u] = true;
  // The kinds in calls::Log's order (calls.h): glProgramUniform{4fv,1i,2f,1f,1fv}.
  static_assert(uint32_t(kVec4) == calls::Log::kVec4 && uint32_t(kInt) == calls::Log::kInt &&
                uint32_t(kVec2) == calls::Log::kVec2 && uint32_t(kFloat) == calls::Log::kFloat &&
                uint32_t(kFloats) == calls::Log::kFloats);
  log.program_uniform(calls::Log::Uniform(i.kind), s.program, s.loc[u], i.count, value, bytes / 4);
}

void Pipeline::use(uint32_t program) {
  if (used_ == program) return;
  gl_.use_program(program);
  used_ = program;
}

void Pipeline::bind(const fshader::Program& p) {
  if (p.linked != 0) {
    use(p.linked);
    return;
  }
  gl_.use_program(0);
  used_ = 0;  // under the lever a pending pair's pipeline (fshader.h set_pair_queue)
  gl_.bind_program_pipeline(p.pipeline);
}

Pipeline::~Pipeline() {
  targets_.watch(nullptr);
  // Opt-in (PICA_REPLAY_DEFER_LOG=1): how long the lists were, on stderr at the end.
  const char* defer_log = getenv("PICA_REPLAY_DEFER_LOG");
  if (deferred_runs_ != 0 && defer_log != nullptr && strcmp(defer_log, "1") == 0)
    fprintf(stderr, "pica-replay: deferred %llu draw calls in %llu lists, at most %u in one\n",
            (unsigned long long)deferred_draws_, (unsigned long long)deferred_runs_,
            deferred_most_);
  for (uint32_t i = 0; i < sent_cap_; ++i) {
    if (sent_[i] == nullptr) continue;
    free(sent_[i]->last);
    free(sent_[i]);
  }
  free(sent_);
  for (uint32_t i = 0; i < unknowns_; ++i) {
    const GLuint t[2] = {unknown_[i].tag, unknown_[i].copy};
    glDeleteTextures(2, t);
  }
  if (query_ != 0) glDeleteQueries(1, &query_);
  free(held_);  // a draw still held is not drawn (nothing shows it any more)
  for (Held* h : pool_) {
    if (h == nullptr) continue;
    free(h->snap);
    free(h);
  }
  free(variants_);
  if (ubo_ != 0) glDeleteBuffers(1, &ubo_);
  if (vao_ == 0) return;
  glDeleteVertexArrays(1, &vao_);
  glDeleteBuffers(2, stream_);
}

// The replay's bytes at physical `addr`, all `size` of them in VRAM or in FCRAM, or nullptr.
const uint8_t* Pipeline::at(uint32_t addr, uint64_t size) const {
  if (addr >= pica::kVramPhysical && addr - pica::kVramPhysical + size <= pica::kVramBytes)
    return vram_ + (addr - pica::kVramPhysical);
  if (addr >= kFcramPhysical && addr - kFcramPhysical + size <= kFcramBytes)
    return fcram_ + (addr - kFcramPhysical);
  return nullptr;
}

bool Pipeline::unknown_alpha(uint64_t addr, uint64_t size) const {
  for (uint32_t i = 0; i < unknowns_; ++i) {
    const UnknownAlpha& u = unknown_[i];
    const uint64_t bytes = uint64_t(u.width) * u.height * 4;  // RGBA8 (pica::framebuffer)
    if (addr < u.addr + bytes && u.addr < addr + size) return true;
  }
  return false;
}

bool Pipeline::make_tag(UnknownAlpha* u) {
  GLuint t[2];
  glGenTextures(2, t);
  u->tag = t[0], u->copy = t[1];
  uint8_t* zero = static_cast<uint8_t*>(calloc(size_t(u->gw) * u->gh, 1));
  if (zero == nullptr) return false;
  // Unit 3: units 0-2 are the texture units' (textures.h), bound for the draw being set up.
  glActiveTexture(GL_TEXTURE3);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (GLuint texture : t) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, GLsizei(u->gw), GLsizei(u->gh));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(u->gw), GLsizei(u->gh), GL_RED,
                    GL_UNSIGNED_BYTE, zero);
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  free(zero);
  return glGetError() == GL_NO_ERROR;
}

// The draw's fixed-function state but the blend's, each item sent only when it differs from what
// this class sent last or is not known (pipeline.h, State); nothing is known after a Targets pass.
void Pipeline::draw_state(const pica::Draw& d) {
  if (targets_.state_restores() != restores_seen_) {
    restores_seen_ = targets_.state_restores();
    have_ = 0;
  }
  {
    // At the bound buffers' scale (targets.h): each edge rounded, x0 = round(k x) and x1 =
    // round(k (x + w)), so that viewports that meet at 1x meet at the scale.
    const targets::Scale k = targets_.bound_scale();
    const int32_t x0 = targets::scaled_x(d.viewport_x, k), y0 = targets::scaled_y(d.viewport_y, k);
    const int32_t x1 = targets::scaled_x(d.viewport_x + int32_t(d.viewport_w), k);
    const int32_t y1 = targets::scaled_y(d.viewport_y + int32_t(d.viewport_h), k);
    const int32_t vp[4] = {x0, y0, x1 - x0, y1 - y0};
    if (!(have_ & kHaveViewport) || memcmp(vp, state_.viewport, sizeof vp) != 0) {
      gl_.viewport(vp[0], vp[1], vp[2], vp[3]);
      ++state_sends_;
      memcpy(state_.viewport, vp, sizeof vp);
    }
  }
  // FACECULLING_CONFIG 1 and 2 name the culled face, both with counter-clockwise front faces
  // (https://www.3dbrew.org/wiki/GPU/Internal_Registers: "Front Face (Counter Clockwise)" and
  // "Back Face (Counter Clockwise)"; gbatek: 1 "Show Back", 2 "Show Front"), in GL's window
  // axes.
  if (!(have_ & kHaveCull) || state_.cull != d.cull) {
    if (d.cull != 0) {
      gl_.enable(GL_CULL_FACE);
      gl_.front_face(GL_CCW);
      gl_.cull_face(d.cull == 1 ? GL_FRONT : GL_BACK);
    } else {
      gl_.disable(GL_CULL_FACE);
    }
    state_.cull = d.cull;
    ++state_sends_;
  }
  if (!(have_ & kHaveFixed)) {
    // "Setting the 'Depth test enabled' bit to 0 will not also disable depth writes. It will
    // instead behave as if the depth function were set to 'Always'"
    // (https://www.3dbrew.org/wiki/GPU/Internal_Registers, GPUREG_DEPTH_COLOR_MASK): GL's test
    // stays on.
    gl_.enable(GL_DEPTH_TEST);
    // GL's own steps after the fragment shader that the PICA's registers do not ask for are off:
    // fragment_ops() passed no scissor test, no stencil test.
    gl_.disable(GL_SCISSOR_TEST);
    gl_.disable(GL_STENCIL_TEST);
    gl_.disable(GL_DITHER);
    gl_.disable(GL_POLYGON_OFFSET_FILL);
    gl_.disable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    ++state_sends_;
  }
  const uint32_t depth_func = d.depth_test ? kDepthFuncs[d.depth_func] : GL_ALWAYS;
  if (!(have_ & kHaveDepthFunc) || state_.depth_func != depth_func) {
    gl_.depth_func(depth_func);
    state_.depth_func = depth_func;
    ++state_sends_;
  }
  depth_mask(d.depth_write);
  const bool mask[4] = {d.colour_write[0], d.colour_write[1], d.colour_write[2], d.colour_write[3]};
  colour_mask(mask);
  have_ |= kHaveViewport | kHaveCull | kHaveFixed | kHaveDepthFunc;
}

void Pipeline::depth_mask(bool on) {
  if ((have_ & kHaveDepthMask) && state_.depth_mask == on) return;
  gl_.depth_mask(on);
  ++state_sends_;
  state_.depth_mask = on;
  have_ |= kHaveDepthMask;
}

void Pipeline::colour_mask(const bool mask[4]) {
  if ((have_ & kHaveMask) && memcmp(mask, state_.mask, sizeof state_.mask) == 0) return;
  gl_.colour_mask(mask[0], mask[1], mask[2], mask[3]);
  ++state_sends_;
  memcpy(state_.mask, mask, sizeof state_.mask);
  // glColorMask sets the mask of all active draw buffers
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glColorMask.xhtml, listed in
  // docs/reference/SOURCES.md): attachment 1's is set again (draw()).
  have_ = (have_ | kHaveMask) & ~kHaveMask1;
}

bool Pipeline::refuse(uint32_t reg, const char* what, uint32_t* stop) {
  // The register's name as pica::format_stop() gives it ("pica: STOP NAME (0xID) frame 0").
  char name[96];
  pica::Status s;
  s.stop = pica::Stop::kRegister;
  s.id = reg;
  pica::format_stop(s, name, sizeof name);
  if (char* f = strstr(name, " frame ")) *f = 0;
  snprintf(stop_line_, sizeof stop_line_, "%s %s", name + strlen("pica: STOP "), what);
  stop_case_ = stop_line_;
  *stop = reg;
  return false;
}

bool Pipeline::reserve(int w, uint32_t target, uint64_t bytes) {
  // Each array may start up to 3 bytes after the one before: 3 per array (12 at most) spare.
  if (bytes + 36 > kStreamBytes) return false;
  if (stream_end_[w] + bytes + 36 <= kStreamBytes) return true;
  // kLeverDirect: the listed draws read the store given up here; they are made first.
  run_calls();
  glBindBuffer(target, stream_[w]);
  // "glBufferData creates a new data store ... Any pre-existing data store is deleted"
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glBufferData.xhtml): the draws
  // before it, which GL runs in order, read the old one; so no range of a store is written while
  // a draw may read it, which GL_MAP_UNSYNCHRONIZED_BIT needs ("the result of such previous and
  // any subsequent operations is undefined",
  // https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glMapBufferRange.xhtml, both listed
  // in docs/reference/SOURCES.md).
  glBufferData(target, kStreamBytes, nullptr, GL_STREAM_DRAW);
  stream_end_[w] = 0;
  return true;
}

uint8_t* Pipeline::stream(int w, uint32_t target, uint32_t bytes, uint32_t* at) {
  glBindBuffer(target, stream_[w]);
  // After the array before, at a multiple of 4 bytes: an attribute's components (1, 2 or 4
  // bytes) are aligned to their size from the start of its array (draw.cpp).
  const uint32_t end = (stream_end_[w] + 3) & ~3u;
  if (uint64_t(end) + bytes > kStreamBytes) return nullptr;  // reserve() was not asked first
  *at = end;
  stream_end_[w] = end + bytes;
  if (bytes == 0) return reinterpret_cast<uint8_t*>(at);  // nothing to write; not nullptr
  return static_cast<uint8_t*>(glMapBufferRange(
      target, GLintptr(end), GLsizeiptr(bytes),
      GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT));
}

bool Pipeline::draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t* stop) {
  if (poll_ != nullptr) poll_(poll_ctx_);
  profile::Scope scope(profile::kDraw);
  stop_case_ = nullptr;
  // kLeverDirect (pipeline.h): this draw's GL calls listed, made at the next flush point.
  gl_.set_on(holds_ && (levers & kLeverDirect) == 0);
  // Repeats (pipeline.h): a repeat of the held draw is one more instance of it (from
  // the second on, of its instanced variant); anything else draws the held draw first.
  if (slots_on()) {
    if (join_slot(gpu, d)) return true;
  } else if (held_ != nullptr && held_->n != 0) {
    bool join = repeats(gpu, d);
    if (join && held_->variant == 0 && !make_variant(gpu)) {
      fprintf(stderr, "pica-replay: no instanced variant of the held draw's program: repeats off\n");
      join = hold_ok_ = false;  // ours; the draws are drawn one by one from here on
    }
    // The buffers marked drawn into, as bind() would for this draw (no GL call).
    if (join && targets_.redraw(gpu)) {
      Held& h = *held_;
      memcpy(h.c[h.n], gpu.vsh_floats(), sizeof h.c[0]);
      ++h.n;
      ++joined_;
      return true;
    }
    issue_held();
  }
  *stop = 0x111;  // a GL failure of a held draw (ours)
  if (held_failed_) return false;
  std::optional<profile::Scope> part;  // the draw's parts (profile.h)
  part.emplace(profile::kDrawArrays);
  static const char kReads[] = "reads a colour buffer's alpha left unknown by lighting off";
  // The indices: the vertices from the smallest to the largest are fetched, and the indices
  // rebased to the smallest.
  const uint8_t* list = at(d.index_addr, uint64_t(d.count) * 2);
  *stop = 0x227;
  if (list == nullptr) return false;
  if (unknown_alpha(d.index_addr, uint64_t(d.count) * 2)) return refuse(0x227, kReads, stop);
  *stop = 0x111;  // a GL failure, or a write-back that fails, is not the guest's (targets.h)
  if (!targets_.sync(d.index_addr, d.count * 2, false)) return false;
  uint32_t lo = 0xFFFF, hi = 0;
  for (uint32_t i = 0; i < d.count; ++i) {
    uint16_t x;
    memcpy(&x, list + 2 * i, 2);  // the guest's memory: no alignment assumed
    if (x < lo) lo = x;
    if (x > hi) hi = x;
  }
  if (vao_ == 0) {
    glGenVertexArrays(1, &vao_);
    glGenBuffers(2, stream_);
    for (int w = 0; w < 2; ++w) {
      glBindBuffer(w == 0 ? GL_ARRAY_BUFFER : GL_ELEMENT_ARRAY_BUFFER, stream_[w]);
      glBufferData(w == 0 ? GL_ARRAY_BUFFER : GL_ELEMENT_ARRAY_BUFFER, kStreamBytes, nullptr,
                   GL_STREAM_DRAW);
    }
  }
  glBindVertexArray(vao_);  // the index buffer bound below is the vertex array's
  {
    if (!reserve(1, GL_ELEMENT_ARRAY_BUFFER, uint64_t(d.count) * 2)) return false;
    uint8_t* m = stream(1, GL_ELEMENT_ARRAY_BUFFER, d.count * 2, &index_at_);
    if (m == nullptr) return false;
    for (uint32_t i = 0; i < d.count; ++i) {
      uint16_t x;
      memcpy(&x, list + 2 * i, 2);
      x = uint16_t(x - lo);
      memcpy(m + 2 * i, &x, 2);
    }
    if (d.count != 0 && glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER) != GL_TRUE) return false;
  }
  // The vertex arrays, one after another in the vertex stream, all of a draw in one store: a
  // draw binds the buffer, so arrays left in a store given up would be read from the new one.
  {
    uint64_t all = 0;
    for (uint32_t b = 0; b < 12; ++b)
      if (d.buffer[b].used) all += uint64_t(hi - lo + 1) * d.buffer[b].stride;
    if (!reserve(0, GL_ARRAY_BUFFER, all)) return false;
  }
  // The arrays are checked first, then mapped as one range and copied. Each array keeps the
  // offset stream() gave it before (after the one before, at a multiple of 4).
  const uint8_t* from[12] = {};
  uint32_t bytes_of[12] = {}, first_at = 0, end_at = 0;
  bool any = false;
  for (uint32_t b = 0; b < 12; ++b) {
    const pica::VertexBuffer& v = d.buffer[b];
    if (!v.used) continue;
    const uint64_t first = uint64_t(v.addr) + uint64_t(lo) * v.stride;
    const uint64_t bytes = uint64_t(hi - lo + 1) * v.stride;
    const uint8_t* p = first >> 32 ? nullptr : at(uint32_t(first), bytes);
    *stop = 0x203 + 3 * b;
    if (p == nullptr) return false;
    if (unknown_alpha(first, bytes)) return refuse(0x203 + 3 * b, kReads, stop);
    *stop = 0x111;
    if (!targets_.sync(uint32_t(first), uint32_t(bytes), false)) return false;
    const uint32_t a = (stream_end_[0] + 3) & ~3u;  // reserve() made room for all of them
    vertex_at_[b] = a;
    stream_end_[0] = a + uint32_t(bytes);
    from[b] = p, bytes_of[b] = uint32_t(bytes);
    if (!any) first_at = a;
    any = true;
    end_at = stream_end_[0];
  }
  if (any && end_at > first_at) {
    glBindBuffer(GL_ARRAY_BUFFER, stream_[0]);
    uint8_t* m = static_cast<uint8_t*>(glMapBufferRange(
        GL_ARRAY_BUFFER, GLintptr(first_at), GLsizeiptr(end_at - first_at),
        GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT));
    if (m == nullptr) return false;
    for (uint32_t b = 0; b < 12; ++b)
      if (from[b] != nullptr) memcpy(m + (vertex_at_[b] - first_at), from[b], bytes_of[b]);
    if (glUnmapBuffer(GL_ARRAY_BUFFER) != GL_TRUE) return false;
  }
  part.reset();
  part.emplace(profile::kDrawGl);
  // The attributes, at the input register each feeds; the other registers get no array. Only
  // the registers whose enable changed since the last draw are told. Binding vao_ makes "no
  // change ... to the state of the vertex array object"
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glBindVertexArray.xhtml, listed in
  // docs/reference/SOURCES.md), and nothing but this class binds vao_ (targets.cpp binds its
  // own).
  // ASSUMPTION: an array's enable is state of the bound vertex array object; flips if a draw
  // after another object's bind lacks an attribute, which the tests and a capture's picture
  // would show.
  uint32_t arrays = 0;
  gl_.bind_buffer(GL_ARRAY_BUFFER, stream_[0]);
  for (uint32_t c = 0; c < d.attributes; ++c) {
    const pica::Attribute& a = d.attr[c];
    if (a.fixed) {
      gl_.vertex_attrib4fv(a.reg, a.value);
      continue;
    }
    gl_.vertex_attrib_pointer(a.reg, a.size, kTypes[a.type], int32_t(d.buffer[a.buffer].stride),
                              vertex_at_[a.buffer] + a.offset);
    arrays |= 1u << a.reg;
  }
  for (GLuint reg = 0; reg < 16; ++reg) {
    if (((arrays ^ enabled_) >> reg & 1) == 0) continue;
    if (arrays >> reg & 1) gl_.enable_vertex_attrib_array(reg);
    else gl_.disable_vertex_attrib_array(reg);
  }
  enabled_ = arrays;
  // The colour and depth buffers, and the state of the draw. GL's window coordinates are the
  // buffer's own axes: x along FRAMEBUFFER_DIM's first, y its rows, window row y held in memory
  // row height - 1 - y (targets.cpp).
  // A depth buffer over a colour buffer of unknown alpha, or a colour buffer laid over one
  // another way, would take those bytes for depth, stencil or colour.
  part.reset();
  part.emplace(profile::kDrawConfig);
  pica::Framebuffer fb;
  uint32_t same = kUnknownBuffers;
  *stop = pica::framebuffer(gpu, &fb);  // pica::draw_config() passed it
  if (*stop != pica::kNumRegs) return false;
  {
    const uint64_t bytes = uint64_t(fb.width) * fb.height * 4;
    if (unknown_alpha(fb.depth_addr, bytes)) return refuse(0x11C, kReads, stop);
    for (uint32_t i = 0; i < unknowns_; ++i) {
      const UnknownAlpha& u = unknown_[i];
      if (u.addr == fb.colour_addr && u.width == fb.width && u.height == fb.height) same = i;
      else if (fb.colour_addr < u.addr + uint64_t(u.width) * u.height * 4 &&
               u.addr < fb.colour_addr + bytes)
        return refuse(0x11D, kReads, stop);
    }
  }
  part.reset();
  part.emplace(profile::kDrawGl);
  *stop = targets_.bind(gpu);
  if (*stop != pica::kNumRegs) return false;
  draw_state(d);
  // The colour mask, set again just before the draw (the blend's count writes nothing).
  bool mask[4] = {d.colour_write[0], d.colour_write[1], d.colour_write[2], d.colour_write[3]};
  // The vertex shader: from the cache, or translated and compiled. Every input register it reads
  // must be fed by an attribute of the draw: another would read GL's current value, which is not
  // the PICA's.
  part.reset();
  part.emplace(profile::kDrawConfig);
  pica::VshConfig v;
  *stop = pica::vsh_config(gpu, &v);
  if (*stop != pica::kNumRegs) return false;
  uint32_t shader, inputs, fed = 0;
  shaders_.set_lazy(fshader::binary_dir_set());  // compiled only to link
  *stop = shaders_.get(gpu, v, &shader, &inputs);
  if (*stop != pica::kNumRegs) return false;
  for (uint32_t c = 0; c < d.attributes; ++c) fed |= 1u << d.attr[c].reg;
  *stop = 0x2BB;
  if ((inputs & ~fed) != 0) return false;
  // The combiner, then the texture units its stages read; a texture unit enabled that no stage
  // reads changes no pixel. Each unit's memory is synced with the targets first, all of them
  // before any is bound, so that no write-back drops a texture this draw has bound. Then the
  // fragment operations.
  pica::Combiner c;
  *stop = pica::combiner_config(gpu, &c);
  if (*stop != pica::kNumRegs)  // with lighting on, by name and reason (pica::Combiner::stop_why)
    return c.stop_why != nullptr ? refuse(*stop, c.stop_why, stop) : false;
  // The lights' terms and Fresnel read the quaternion and, where the secondary colour or
  // Fresnel needs it, the view vector (pica::combiner_glsl stops too, but a program the cache
  // holds is not translated again).
  *stop = 0x050;
  if (c.lit && (c.lit_light[1][3] != 0 || pica::lit_needs_quat(c.lit_shape)) &&
      !pica::combiner_lit_mapped(c, v))
    return false;
  // The alpha test on with function Never ("0 Never", GPUREG_FRAGOP_ALPHA_TEST,
  // https://www.3dbrew.org/wiki/GPU/Internal_Registers): every fragment fails it and writes
  // neither colour nor depth, and fragment_ops() stops at what else could write (stencil, early
  // depth, gas). Such a draw changes no pixel whatever its combiner computes, so no texture unit
  // is read and nothing is drawn. The targets stay bound and marked as above, as for any draw.
  // ASSUMPTION: a fragment that fails the alpha test writes neither colour nor depth; flips if a
  // capture shows a draw with alpha test Never changing a pixel.
  if (pica::Fragment never; pica::fragment_config(gpu, &never) == pica::kNumRegs &&
                            never.alpha_func == 0) {
    *stop = pica::fragment_ops(gpu);
    return *stop == pica::kNumRegs;
  }
  const uint32_t units = c.sources >> pica::kSrcTexture0 & 7;
  pica::TexUnit t[3];
  const uint8_t* texels[3] = {};
  float bias[3] = {0, 0, 0};
  float border[3][4] = {};
  int32_t border_axes = 0;
  const bool border_clamp = glcompat::border_clamp();
  for (uint32_t n = 0; n < 3; ++n) {
    if (!(units >> n & 1)) continue;
    uint8_t uv[2];
    *stop = pica::texunit_config(gpu, n, &t[n]);
    if (*stop != pica::kNumRegs) return false;
    memcpy(border[n], t[n].border_colour, sizeof border[n]);
    if (!border_clamp && t[n].wrap_s == pica::kWrapBorder) border_axes |= 1 << (2 * n);
    if (!border_clamp && t[n].wrap_t == pica::kWrapBorder) border_axes |= 2 << (2 * n);
    *stop = 0x050;
    if (!pica::texunit_coords(v, n, uv)) return false;
    texels[n] = at(t[n].addr, t[n].bytes);
    *stop = pica::texunit_reg(n, 4);
    if (texels[n] == nullptr) return false;
    if (unknown_alpha(t[n].addr, t[n].bytes))
      return refuse(pica::texunit_reg(n, 4), kReads, stop);
    *stop = 0x111;
    // A TextureCopy held in GL that this texture takes (textures.h) stays there.
    if (!targets_.sync(t[n].addr, t[n].bytes, false, nullptr, &t[n])) return false;
    bias[n] = t[n].bias;
  }
  // A held copy goes into a texture at once: what the listed draws sampled goes to GL first.
  for (uint32_t n = 0; n < 3; ++n)
    if ((units >> n & 1) && textures_.copy_due(t[n])) {
      run_calls();
      break;
    }
  for (uint32_t n = 0; n < 3; ++n) {
    if (!(units >> n & 1)) continue;
    *stop = textures_.bind(n, t[n], texels[n], gl_);
    if (*stop != pica::kNumRegs) return false;
  }
  *stop = 0x111;  // the text not fitting is ours
  if (units != 0) {
    TextFrom from = {units, v.outputs, v.semantics, {}, {}};
    memcpy(from.texcoord, v.texcoord, sizeof from.texcoord);
    if (!text_made_ || memcmp(&from, &text_from_, sizeof from) != 0) {
      text_made_ = false;
      if (!pica::texunit_glsl(c, v, units, text_, sizeof text_)) return false;
      text_from_ = from;
      text_made_ = true;
    }
  }
  *stop = pica::fragment_ops(gpu);
  if (*stop != pica::kNumRegs) return false;
  pica::Fragment f;
  pica::fragment_config(gpu, &f);  // fragment_ops() passed it
  pica::Fog fog;  // fragment_ops() passed it
  pica::fog_config(gpu, &fog);
  c.fog = fog.on;
  // The blend's colour channels read the source alpha with the function values 6, 7 ("Source
  // alpha", "One minus source alpha") and the destination alpha with 8, 9 (14, "Source alpha
  // saturate", stopped in fragment_config()); its alpha half writes only the alpha
  // (https://www.3dbrew.org/wiki/GPU/Internal_Registers, GPUREG_BLEND_FUNC). What else
  // fragment_ops() lets through reads no alpha but the alpha test: the fog leaves it unchanged
  // (fog.cpp).
  auto colour_reads = [&f](uint8_t lo, uint8_t hi) {
    return f.blend && ((f.src[0] >= lo && f.src[0] <= hi) || (f.dst[0] >= lo && f.dst[0] <= hi));
  };
  // Over a listed buffer the destination alpha's blend is counted first, per pixel, below.
  const bool count = same != kUnknownBuffers && colour_reads(8, 9);
  static const char kShown[] = "with lighting off reaches the alpha test or the blend's colour";
  // A draw whose colour channels depend on the lighting's output (below): an alpha test on an
  // alpha that depends on it too would pass or fail by the stand-in; one whose alpha alone does,
  // the alpha test or a blend reading the source alpha (pica::lighting_off_shown).
  if (const uint32_t r = pica::lighting_off_shown(c, f); r != pica::kNumRegs)
    return refuse(r, kShown, stop);
  if (c.unknown_alpha && !c.unknown_rgb) {
    if (d.colour_write[3] && same == kUnknownBuffers) {
      if (unknowns_ == kUnknownBuffers)
        return refuse(0x11D, "is a fifth colour buffer left with an unknown alpha", stop);
      UnknownAlpha& u = unknown_[unknowns_];
      // The record is at the buffer's GL size (targets.h, tag()): bind() ran above.
      u = {fb.colour_addr, fb.width, fb.height, 0, 0, targets_.bound_gl_width(),
           targets_.bound_gl_height()};
      same = unknowns_++;
      *stop = 0x111;  // GL's failure, not the guest's
      direct();  // make_tag() binds a texture of its own
      if (!make_tag(&u)) return false;
    }
    // The alpha is not written: what the buffer held stays, whatever the value.
    mask[3] = false;
  }
  fshader::Program program;
  const char* units_text = units != 0 ? text_ : nullptr;
  const bool linked = (levers & kLeverSeparable) == 0;
  *stop = programs_.get(c, v, shader, units_text, &program, f.alpha_func, pica::kCountNone,
                        &shaders_, linked, d.w_buffer);
  if (*stop != pica::kNumRegs) return false;
  // The uniforms of the draw's program, and of the count's: the values vshader::set_uniforms,
  // fshader::set_uniforms, textures::set_uniforms and fshader::set_fog_uniforms set, through
  // the program's record of what it was sent last (sent()). The program is a pipeline of two
  // separate programs (fshader.h), each with its own record, the vertex one's shared by every
  // pipeline of that vertex shader. glUseProgram(0): a program in use would override the
  // pipeline (https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glBindProgramPipeline.xhtml,
  // listed in docs/reference/SOURCES.md), and targets.cpp's own passes leave theirs in use.
  // Without kLeverSeparable one linked program, one record for both stages (bind(), Sent).
  auto uniforms = [&](const fshader::Program& p) {
    bind(p);
    Sent& vs = sent(p.linked != 0 ? p.linked : p.vertex);
    const GLint bools = GLint(v.bools);
    const float depth[2] = {d.depth_scale, d.depth_offset};
    set(vs, kUC, &v.c[0][0]);
    set(vs, kUB, &bools);
    set(vs, kUDepth, depth);
    Sent& s = sent(p.linked != 0 ? p.linked : p.fragment);
    set(s, kUDepth, depth);  // the W-buffer fragment shader reads it too; absent on the Z path
    set(s, kUConst, &c.constant[0][0]);
    set(s, kUBuffer, c.buffer_colour);  // none where no stage reads the buffer
    if (c.lit) {  // lighting on (lighting.h); each only where the program declares it
      set(s, kULit, c.lit_primary);
      set(s, kULight, &c.lit_light[0][0]);
      set(s, kUSpec, &c.lit_spec[0][0]);
      set(s, kULutD0, c.lit_lut);
      set(s, kULutFr, c.lit_fr_lut);
      set(s, kUAtten, &c.lit_atten[0][0]);
      set(s, kULutDa, c.lit_da_lut);
    }
    for (uint32_t n = 0; n < 3; ++n) {
      const GLint unit = GLint(n);
      if (units >> n & 1) set(s, Uniform(kUSampler0 + n), &unit);
    }
    set(s, kUBias, bias);
    set(s, kUBorder, border);
    set(s, kUBorderAxes, &border_axes);
    if (fog.on) {
      const float colour[4] = {fog.colour[0], fog.colour[1], fog.colour[2], fog.flip ? 1.0f : 0.0f};
      set(s, kUFogColour, colour);
      set(s, kUFogLut, &fog.lut[0][0]);
    }
    // The alpha test's reference (in the shader).
    const float ref = float(f.alpha_ref);
    set(s, kUAlphaRef, &ref);
    // The record's value where the draw writes it: 1 for an alpha left unknown.
    const float tag = c.unknown_alpha ? 1.0f : 0.0f;
    set(s, kUTagValue, &tag);
  };
  part.reset();
  part.emplace(profile::kDrawGl);
  uniforms(program);
  // A Targets pass since draw_state() (a sync of this draw's textures) put back what it saved,
  // but not attachment 1's blend: then all of it is sent again. From here to the draw call
  // nothing runs a pass (every sync of the draw came before), so what is known stays so.
  if (targets_.state_restores() != restores_seen_) draw_state(d);
  const GLenum mode = d.primitive == pica::Primitive::kTriangles ? GL_TRIANGLES : GL_TRIANGLE_STRIP;
  // The indices were rebased to the smallest, so they lie in [0, hi - lo]; "start ... the
  // minimum array index contained in indices", "end ... the maximum"
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glDrawRangeElements.xhtml, listed
  // in docs/reference/SOURCES.md). Told so, GL need not find them itself.
  const GLuint last = d.count != 0 ? GLuint(hi - lo) : 0;
  // A draw whose colour channels depend on the lighting's output with lighting off
  // (pica::Combiner::unknown_rgb; no saved page gives that value). It is run with nothing
  // written under an occlusion query, its depth test and alpha test as they are (the alpha's
  // own value known, above). A fragment that passes both would write a colour made of the value:
  // the draw stops by name. When none passes, the draw writes no colour, depth or stencil
  // whatever the value (a fragment that fails the alpha test writes neither colour nor depth, as
  // assumed above; one that fails the depth test none either, GL's depth test standing for the
  // PICA's as in every draw), and nothing more is done.
  //
  // Narrower where the colour does not depend on the value (pica::zero_factor): the value is one
  // factor of a Modulate whose result later stages pass on unchanged. Then only fragments whose
  // other factor is not exactly 0 in all three channels are counted (pica::kCountFactorNonZero);
  // when none is, every fragment that passes has the colour 0 x value = 0, whatever the value,
  // and the draw is done as any other draw (below): the fog and the blend take that colour and
  // read no source 1 or 2 (fragment_ops(), fog.cpp), and the alpha is known
  // (!c.unknown_alpha).
  // ASSUMPTION: a factor that is exactly 0.0 here is 0 on the PICA too (a texel, colour or
  // constant of 8 bits is 0 here only where its bits are; a factor the PICA would round to 0
  // but that is above 0.0 here is counted, which only stops); flips if a factor 0.0 here is
  // found above 0 on a 3DS.
  if (c.unknown_rgb) {
    // The count's query and its result are GL's at once: what is listed goes first.
    direct();
    const bool zero = pica::zero_factor(c, nullptr, nullptr);
    if (zero) {
      fshader::Program counter;
      *stop = programs_.get(c, v, shader, units_text, &counter, f.alpha_func,
                            pica::kCountFactorNonZero, &shaders_, linked, d.w_buffer);
      if (*stop != pica::kNumRegs) return false;
      uniforms(counter);
    }
    const bool none[4] = {false, false, false, false};
    colour_mask(none);
    depth_mask(false);
    if (query_ == 0) glGenQueries(1, &query_);
    glBeginQuery(GL_ANY_SAMPLES_PASSED, query_);
    glDrawRangeElements(mode, 0, last, GLsizei(d.count), GL_UNSIGNED_SHORT,
                        reinterpret_cast<const void*>(uintptr_t(index_at_)));
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    GLuint any = 0;
    const uint64_t q0 = profile::on ? profile::now_ns() : 0;
    glGetQueryObjectuiv(query_, GL_QUERY_RESULT, &any);
    if (profile::on) profile::query_ns += profile::now_ns() - q0, ++profile::query_count;
    *stop = 0x111;
    if (glGetError() != GL_NO_ERROR) return false;
    if (any != 0) return refuse(c.unknown_reg, "with lighting off reaches a colour", stop);
    *stop = pica::kNumRegs;
    if (!zero) return true;
    bind(program);
  }
  // The blend: the equations and function values as GL's of the same names, RGB and alpha apart
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glBlendFuncSeparate.xhtml),
  // BLEND_COLOR as GL's constant
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glBlendColor.xhtml); never on the
  // record (attachment 1). glEnable(GL_BLEND) turns blending on for all draw buffers
  // (https://registry.khronos.org/OpenGL/extensions/EXT/EXT_draw_buffers_indexed.txt), the
  // capability of https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glEnable.xhtml (both
  // listed in docs/reference/SOURCES.md); the indexed disable turns attachment 1's off again
  // each time. The equations are state like the factors: sent only when they change.
  if (f.blend) {
    if (!(have_ & kHaveBlend) || !state_.blend) {
      gl_.enable(GL_BLEND);
      gl_.disablei(GL_BLEND, 1);
      ++state_sends_;
    }
    const uint32_t func[4] = {kBlendFactors[f.src[0]], kBlendFactors[f.dst[0]],
                              kBlendFactors[f.src[1]], kBlendFactors[f.dst[1]]};
    if (!(have_ & kHaveBlendFunc) || memcmp(func, state_.blend_func, sizeof func) != 0) {
      gl_.blend_func_separate(func[0], func[1], func[2], func[3]);
      ++state_sends_;
      memcpy(state_.blend_func, func, sizeof func);
      have_ |= kHaveBlendFunc;
    }
    const uint32_t eq[2] = {kBlendEquations[f.eq[0]], kBlendEquations[f.eq[1]]};
    if (!(have_ & kHaveBlendEq) || memcmp(eq, state_.blend_eq, sizeof eq) != 0) {
      gl_.blend_equation_separate(eq[0], eq[1]);
      ++state_sends_;
      memcpy(state_.blend_eq, eq, sizeof eq);
      have_ |= kHaveBlendEq;
    }
    if (!(have_ & kHaveBlendColour) ||
        memcmp(f.colour, state_.blend_colour, sizeof state_.blend_colour) != 0) {
      gl_.blend_colour(f.colour);
      ++state_sends_;
      memcpy(state_.blend_colour, f.colour, sizeof state_.blend_colour);
      have_ |= kHaveBlendColour;
    }
  } else if (!(have_ & kHaveBlend) || state_.blend) {
    gl_.disable(GL_BLEND);
    ++state_sends_;
  }
  state_.blend = f.blend;
  have_ |= kHaveBlend;
  // The record of a listed buffer is attachment 1; any other buffer has none.
  const uint32_t tag = same != kUnknownBuffers ? unknown_[same].tag : 0;
  targets_.tag(tag);
  if (count) {
    direct();  // the copy, the query and its result are GL's at once
    // The fragments of this draw that would blend over a pixel recorded 1: the same draw with the
    // count's program (pica::kCountTagged, reading a copy of the record: GL may not
    // sample a texture it draws into), nothing written, its depth test and alpha test as they
    // are, under an occlusion query. One such fragment stops the draw by name.
    const UnknownAlpha& u = unknown_[same];
    fshader::Program counter;
    *stop = programs_.get(c, v, shader, units_text, &counter, f.alpha_func, pica::kCountTagged,
                          &shaders_, linked, d.w_buffer);
    if (*stop != pica::kNumRegs) return false;
    glcompat::copy_image_sub_data(u.tag, GL_TEXTURE_2D, 0, 0, 0, 0, u.copy, GL_TEXTURE_2D, 0, 0, 0,
                                  0, GLsizei(u.gw), GLsizei(u.gh), 1);
    profile::record(profile::kGlCopies, "alpha record %ux%u", u.gw, u.gh);
    uniforms(counter);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, u.copy);
    const GLint tag_unit = 3;
    set(sent(counter.linked != 0 ? counter.linked : counter.fragment), kUTagMap, &tag_unit);
    const bool none[4] = {false, false, false, false};
    colour_mask(none);
    depth_mask(false);
    if (query_ == 0) glGenQueries(1, &query_);
    glBeginQuery(GL_ANY_SAMPLES_PASSED, query_);
    glDrawRangeElements(mode, 0, last, GLsizei(d.count), GL_UNSIGNED_SHORT,
                        reinterpret_cast<const void*>(uintptr_t(index_at_)));
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    GLuint any = 0;
    // The wait for the result (the GPU runs the draw first) is counted (profile.h).
    const uint64_t q0 = profile::on ? profile::now_ns() : 0;
    glGetQueryObjectuiv(query_, GL_QUERY_RESULT, &any);
    if (profile::on) profile::query_ns += profile::now_ns() - q0, ++profile::query_count;
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    *stop = 0x111;
    if (glGetError() != GL_NO_ERROR) return false;
    if (any != 0) return refuse(0x101, kReads, stop);
    bind(program);
  }
  depth_mask(d.depth_write);
  colour_mask(mask);
  // The record: written where the draw writes its alpha, unless the alpha half's blend makes the
  // new alpha from the one there (factors 4, 5, 8, 9, a destination factor but Zero, or the
  // equations Minimum and Maximum, which fragment_config() passes only with One, One), which
  // leaves what the pixel had, known or not; an alpha left unknown is recorded where the draw's
  // alpha would have been written.
  const bool from_dst = f.blend && (f.src[1] == 4 || f.src[1] == 5 || f.src[1] == 8 ||
                                    f.src[1] == 9 || f.dst[1] != 0);
  const bool mask1 = d.colour_write[3] && (c.unknown_alpha || !from_dst);
  if (!(have_ & kHaveMask1) || state_.mask1 != mask1) {
    gl_.colour_maski(1, mask1, false, false, false);
    ++state_sends_;
    state_.mask1 = mask1;
    have_ |= kHaveMask1;
  }
  const uint32_t changed = profile::on ? count_changes(d, program.id(), units, tag) : 0;
  *stop = 0x111;
  // Repeats (pipeline.h): held instead of drawn, when a repeat could be added to it. Not: the
  // count's and the stand-in's draws (they ran queries above and change the records of unknown
  // alpha), a draw with lighting on (its tables are not compared), and one that reads memory its
  // own colour or depth buffer covers (a repeat would read what the draw before it wrote there).
  if (holds_ && !count && !c.unknown_rgb && !c.unknown_alpha && !c.lit && hold_ok_) {
    const uint64_t fb_bytes = uint64_t(fb.width) * fb.height * 4;
    auto covered = [&fb, fb_bytes](uint64_t addr, uint64_t bytes) {
      return (addr < fb.colour_addr + fb_bytes && fb.colour_addr < addr + bytes) ||
             (addr < fb.depth_addr + fb_bytes && fb.depth_addr < addr + bytes);
    };
    bool reads_own = covered(d.index_addr, uint64_t(d.count) * 2);
    for (uint32_t b = 0; b < 12; ++b)
      if (d.buffer[b].used)
        reads_own |= covered(uint64_t(d.buffer[b].addr) + uint64_t(lo) * d.buffer[b].stride,
                             uint64_t(hi - lo + 1) * d.buffer[b].stride);
    for (uint32_t n = 0; n < 3; ++n)
      if (units >> n & 1) reads_own |= covered(t[n].addr, t[n].bytes);
    // An error the setup above raised is this draw's: it fails the frame here, not at a later
    // check that glGetError() has cleared.
    if (!reads_own && glGetError() != GL_NO_ERROR) return false;
    // Slots (pipeline.h): the draw commutes when the pixel keeps the nearest fragment whatever
    // the order - no blend, no alpha test, every channel written, Less with depth write on.
    const bool commuting = !f.blend && f.alpha_func == 1 && d.depth_test && d.depth_func == 4 &&
                           d.depth_write && fb.depth_write && fb.colour_write && mask[0] &&
                           mask[1] && mask[2] && mask[3] && unknowns_ == 0;
    Held* slot = !reads_own && slots_on() ? open_slot(gpu, d, commuting) : nullptr;
    if (slot != nullptr || (!reads_own && !slots_on() && hold(gpu, d))) {
      Held& h = slot != nullptr ? *slot : *held_;
      h.mode = mode, h.last = last, h.count = d.count, h.index_at = index_at_;
      h.changed = changed, h.pipeline = program.id(), h.program = program;
      h.fog = fog.on;
      if (fog.on) memcpy(h.fog_table, gpu.fog_table(), sizeof h.fog_table);
      h.bools = v.bools;
      if (slot != nullptr && program.linked != 0) snapshot(h, sent(program.linked));
      return true;
    }
  }
  const uint64_t t0 = profile::on ? profile::now_ns() : 0;
  gl_.draw_range_elements(mode, 0, last, int32_t(d.count), GL_UNSIGNED_SHORT, index_at_);
  if (profile::on) add_call_time(changed, profile::now_ns() - t0);
  return glGetError() == GL_NO_ERROR;
}

void Pipeline::add_call_time(uint32_t changed, uint64_t ns) {
  profile::DrawChanges& pc = profile::changes;
  pc.all_ns += ns;
  pc.mask_ns[changed] += ns;
  if (changed == 0) pc.none_ns += ns;
  for (int i = 0; i < profile::kChanges; ++i)
    if (changed >> i & 1) pc.call_ns[i] += ns;
}

namespace {

// Repeats (pipeline.h): the registers a repeat may write with other values than the
// held draw's - the vertex shader's float uniforms, which are its instance's c0-c95, and the
// registers a draw is made of that hold no state the draw reads (pica_names.inc,
// https://www.3dbrew.org/wiki/GPU/Internal_Registers): FINALIZE (0x010), DRAWARRAYS and
// DRAWELEMENTS (0x22E, 0x22F), the fixed attributes' index and data (0x232-0x235: their values
// are compared in the draw), the command
// buffer's sizes, addresses and jumps (0x238-0x23D), RESTART_PRIMITIVE (0x25F),
// VSH_FLOATUNIFORM_INDEX and _DATA0-7 (0x2C0-0x2C8). Every other register must hold the held
// draw's value; the transfer ports whose last word does not show what they wrote (the shader
// program, the fog table) are compared by what they wrote as well.
struct Ignored {
  bool reg[pica::kNumRegs];
  constexpr Ignored() : reg() {
    const uint32_t ids[] = {0x010, 0x22E, 0x22F, 0x232, 0x233, 0x234, 0x235, 0x238, 0x239,
                            0x23A, 0x23B, 0x23C, 0x23D, 0x25F};
    for (uint32_t id : ids) reg[id] = true;
    for (uint32_t id = 0x2C0; id <= 0x2C8; ++id) reg[id] = true;
  }
};
constexpr Ignored kIgnored;
// The registers compared, as runs of ids between the ignored ones.
struct Runs {
  uint16_t at[32], n[32];
  uint32_t count;
  constexpr Runs() : at(), n(), count(0) {
    for (uint32_t i = 0; i < pica::kNumRegs;) {
      if (kIgnored.reg[i]) {
        ++i;
        continue;
      }
      uint32_t j = i;
      while (j < pica::kNumRegs && !kIgnored.reg[j]) ++j;
      at[count] = uint16_t(i), n[count] = uint16_t(j - i), ++count;
      i = j;
    }
  }
};
constexpr Runs kCompared;
static_assert(kCompared.count <= 32);

bool same_attribute(const pica::Attribute& a, const pica::Attribute& b) {
  return a.fixed == b.fixed && a.reg == b.reg && a.type == b.type && a.size == b.size &&
         a.buffer == b.buffer && a.offset == b.offset &&
         (!a.fixed || memcmp(a.value, b.value, sizeof a.value) == 0);
}

// The draws' fields compared one by one (a Draw's padding is not set).
bool same_draw(const pica::Draw& a, const pica::Draw& b) {
  if (a.primitive != b.primitive || a.index_addr != b.index_addr || a.count != b.count ||
      a.attributes != b.attributes || a.cull != b.cull ||
      a.viewport_x != b.viewport_x || a.viewport_y != b.viewport_y ||
      a.viewport_w != b.viewport_w || a.viewport_h != b.viewport_h ||
      memcmp(&a.depth_scale, &b.depth_scale, 4) != 0 ||
      memcmp(&a.depth_offset, &b.depth_offset, 4) != 0 || a.w_buffer != b.w_buffer ||
      a.depth_test != b.depth_test || a.depth_write != b.depth_write ||
      a.depth_func != b.depth_func ||
      memcmp(a.colour_write, b.colour_write, sizeof a.colour_write) != 0)
    return false;
  for (uint32_t i = 0; i < a.attributes && i < 12; ++i)
    if (!same_attribute(a.attr[i], b.attr[i])) return false;
  for (uint32_t i = 0; i < 12; ++i) {
    const pica::VertexBuffer& x = a.buffer[i];
    const pica::VertexBuffer& y = b.buffer[i];
    if (x.used != y.used || (x.used && (x.addr != y.addr || x.stride != y.stride))) return false;
  }
  return true;
}

}  // namespace

bool Pipeline::ubo_ready() {
  if (ubo_slots_ != 0) return true;
  // The uniform buffer's limits (vshader::instance_slots).
  ubo_slots_ = vshader::instance_slots(&ubo_align_);
  if (ubo_slots_ == 0) hold_ok_ = false;  // no room for two instances: every draw by itself
  return ubo_slots_ != 0;
}

bool Pipeline::hold(const pica::Gpu& gpu, const pica::Draw& d) {
  if (held_ == nullptr) {
    if (!ubo_ready()) return false;
    held_ = static_cast<Held*>(calloc(1, sizeof(Held)));
    if (held_ == nullptr) abort();
  }
  fill(*held_, gpu, d);
  return true;
}

void Pipeline::fill(Held& h, const pica::Gpu& gpu, const pica::Draw& d) {
  memcpy(h.regs, gpu.regs(), sizeof h.regs);
  h.d = d;
  h.program_hash = gpu.vsh_program_hash();
  h.restores = targets_.state_restores();
  h.variant = 0;
  memcpy(h.c[0], gpu.vsh_floats(), sizeof h.c[0]);
  h.n = 1;
}

bool Pipeline::repeats(const pica::Gpu& gpu, const pica::Draw& d, const Held& h) const {
  if (h.n >= ubo_slots_ || targets_.state_restores() != h.restores || !same_draw(d, h.d))
    return false;
  const uint32_t* r = gpu.regs();
  for (uint32_t k = 0; k < kCompared.count; ++k)
    if (memcmp(r + kCompared.at[k], h.regs + kCompared.at[k], 4u * kCompared.n[k]) != 0)
      return false;
  if (gpu.vsh_program_hash() != h.program_hash) return false;
  return !h.fog || memcmp(gpu.fog_table(), h.fog_table, sizeof h.fog_table) == 0;
}

bool Pipeline::find_variant(const pica::Gpu& gpu, const Held& h, fshader::Program* vp) {
  const bool linked = (levers & kLeverSeparable) == 0;
  const Variant* made = nullptr;
  Variant pending_variant;
  for (uint32_t i = 0; i < nvariants_ && made == nullptr; ++i)
    if (same_program(variants_[i].of, h.program)) made = &variants_[i];
  if (made == nullptr) {
    // The held draw's configuration again (the registers are the held draw's: repeats()).
    pica::VshConfig v;
    pica::Combiner c;
    pica::Fragment f;
    pica::Fog fog;
    if (pica::vsh_config(gpu, &v) != pica::kNumRegs ||
        pica::combiner_config(gpu, &c) != pica::kNumRegs ||
        pica::fragment_config(gpu, &f) != pica::kNumRegs ||
        pica::fog_config(gpu, &fog) != pica::kNumRegs)
      return false;
    c.fog = fog.on;
    uint32_t shader, inputs;
    if (shaders_.get(gpu, v, &shader, &inputs, ubo_slots_) != pica::kNumRegs) return false;
    const uint32_t units = c.sources >> pica::kSrcTexture0 & 7;
    // The texture units' text of the held draw's own registers, not text_: that is the text of
    // the last draw set up, which under the slots is often another kind's; a variant made with
    // it reads units its text does not declare (no compile, and the slot never joins) or samples
    // at another kind's coordinates.
    char text[sizeof text_];
    if (units != 0 && !pica::texunit_glsl(c, v, units, text, sizeof text)) return false;
    fshader::Program p;
    if (programs_.get(c, v, shader, units != 0 ? text : nullptr, &p, f.alpha_func,
                      pica::kCountNone, &shaders_, linked, h.d.w_buffer) != pica::kNumRegs ||
        glGetError() != GL_NO_ERROR)
      return false;
    // Without kLeverSeparable a variant whose pair is still queued (fshader.h set_pair_queue: its
    // separable pipeline) is not kept: the next run of repeats asks the cache again, and gets
    // the linked program once it is there.
    if (linked && p.linked == 0) {
      pending_variant = {h.program, p};
      made = &pending_variant;
    } else {
      if (nvariants_ == cap_variants_) {
        cap_variants_ = cap_variants_ != 0 ? 2 * cap_variants_ : 16;
        variants_ = static_cast<Variant*>(realloc(variants_, cap_variants_ * sizeof *variants_));
        if (variants_ == nullptr) abort();
      }
      variants_[nvariants_] = {h.program, p};
      made = &variants_[nvariants_++];
    }
  }
  *vp = made->made;
  return true;
}

bool Pipeline::make_variant(const pica::Gpu& gpu) {
  Held& h = *held_;
  fshader::Program vp;
  if (!find_variant(gpu, h, &vp)) return false;
  // Its vertex program's own values, but c, are sent here.
  Sent& vs = sent(vp.linked != 0 ? vp.linked : vp.vertex);
  // The fragment stage's: without the lever the variant's fragment program is the held draw's
  // (one per source, fshader.h), which holds the values sent for it. Without kLeverSeparable the
  // variant is a program of its own, with its own copy of the fragment stage's uniforms: it is
  // given every value the held draw's program holds (its record: the held draw's uniforms() was
  // the last to send to it, a repeat sends none), but c (the variant's are the instances', from
  // the uniform buffer). So a variant shared by several held draws draws each with that draw's
  // values, not those of the draw it was made for. The same between a linked program and a
  // pending pair's separable fragment program, either way (a vertex stage's value sent to a
  // fragment program is nothing: set()); two pipelines of one fragment program share its record
  // and nothing is copied.
  const uint32_t from_id = h.program.linked != 0 ? h.program.linked : h.program.fragment;
  const uint32_t to_id = vp.linked != 0 ? vp.linked : vp.fragment;
  if (from_id != to_id) {
    const Sent& from = sent(from_id);
    Sent& to = sent(to_id);
    for (int u = 0; u < kUniforms; ++u)
      if (u != kUC && from.have[u]) set(to, Uniform(u), from.last + kUniformAt.at[u]);
  }
  const GLint bools = GLint(h.bools);
  const float depth[2] = {h.d.depth_scale, h.d.depth_offset};
  set(vs, kUB, &bools);
  set(vs, kUDepth, depth);
  h.variant = vp.id();
  h.variant_program = vp;
  return true;
}

void Pipeline::before_gl(void* self) { static_cast<Pipeline*>(self)->draw_held(); }

bool Pipeline::draw_held() {
  issue_held();
  run_calls();
  return !held_failed_;
}

void Pipeline::run_calls() {
  // Slots: a run makes the open slots' holes, so nothing joins them after it.
  if (nopen_ != 0 || parked_ != 0) close_slots();
  if (gl_.empty()) {
    npool_ = 0;
    return;
  }
  profile::Scope scope(profile::kDrawGl);
  const uint32_t draws = gl_.run();
  ++deferred_runs_;
  deferred_draws_ += draws;
  if (draws > deferred_most_) deferred_most_ = draws;
  npool_ = 0;
  // An error of a listed call fails the next draw (0x111) and draw_held(), as a held draw's does.
  if (glGetError() != GL_NO_ERROR) held_failed_ = true;
}

void Pipeline::direct() {
  run_calls();
  gl_.set_on(false);
}

bool Pipeline::issue_held() {
  if (slots_on()) {
    close_slots();  // their holes are listed already
    return !held_failed_;
  }
  if (held_ == nullptr || held_->n == 0) return !held_failed_;
  Held& h = *held_;
  const uint32_t n = h.n;
  h.n = 0;
  const uint64_t t0 = profile::on ? profile::now_ns() : 0;
  if (n == 1) {
    gl_.draw_range_elements(h.mode, 0, h.last, int32_t(h.count), GL_UNSIGNED_SHORT, h.index_at);
  } else {
    h.n = n;  // write_instances() reads it
    uint32_t at;
    const bool written = write_instances(h, &at);
    h.n = 0;
    if (!written) {
      held_failed_ = true;
      return false;
    }
    const uint32_t range = ubo_slots_ * pica::kFloatUniforms * 16;
    gl_.bind_buffer_range(GL_UNIFORM_BUFFER, vshader::kInstanceBinding, ubo_, at, range);
    if (h.variant_program.linked != 0) use(h.variant_program.linked);
    else if ((levers & kLeverSeparable) == 0) bind(h.variant_program);  // a pending pair's
    else gl_.bind_program_pipeline(h.variant);
    // ASSUMPTION: GL draws the instances in order, instance i's triangles before instance i + 1's,
    // as the n draws were ("glDrawElementsInstanced behaves identically to glDrawElements except
    // that primcount instances of the set of elements are executed",
    // https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glDrawElementsInstanced.xhtml,
    // listed in docs/reference/SOURCES.md); flips if a blended repeat's picture differs from the
    // draws one by one.
    gl_.draw_elements_instanced(h.mode, int32_t(h.count), GL_UNSIGNED_SHORT, h.index_at,
                                int32_t(n));
    ++instanced_calls_;
  }
  if (profile::on) {
    add_call_time(h.changed, profile::now_ns() - t0);
    profile::changes.joined += n - 1;
    if (n > 1) ++profile::changes.instanced;
  }
  if (glGetError() != GL_NO_ERROR) held_failed_ = true;
  return !held_failed_;
}

uint32_t Pipeline::count_changes(const pica::Draw& d, uint32_t pipeline, uint32_t units,
                                 uint32_t tag) {
  Seen now = {};
  now.valid = true;
  now.primitive = d.primitive;
  now.restores = targets_.state_restores();
  now.loads = uint32_t(profile::count[profile::kLoad]);
  now.fbo = targets_.bound_fbo();
  now.tag = tag;
  now.pipeline = pipeline;
  now.units = units;
  for (uint32_t n = 0; n < 3; ++n)
    if (units >> n & 1) now.texture[n] = textures_.bound(n);
  now.sampler_calls = textures_.sampler_calls();
  now.uniform_sends = g_uniform_sends;
  now.state_sends = state_sends_;
  now.attributes = d.attributes;
  for (uint32_t c = 0; c < d.attributes && c < 12; ++c) {
    const pica::Attribute& a = d.attr[c];
    uint32_t* k = now.attr[c];
    k[0] = uint32_t(a.reg) | uint32_t(a.type) << 8 | uint32_t(a.size) << 16 | uint32_t(a.fixed) << 24;
    if (a.fixed) {
      memcpy(&k[1], a.value, sizeof a.value);
    } else {
      k[1] = d.buffer[a.buffer].stride;
      k[2] = a.offset;
    }
  }
  for (uint32_t b = 0; b < 12; ++b) now.addr[b] = d.buffer[b].used ? d.buffer[b].addr : 0;
  uint32_t changed = (1u << profile::kChanges) - 1;
  const Seen& was = seen_;
  if (was.valid) {
    changed = 0;
    if (now.restores != was.restores) changed |= 1u << profile::kChPass;
    if (now.loads != was.loads || now.fbo != was.fbo || now.tag != was.tag)
      changed |= 1u << profile::kChTarget;
    if (now.pipeline != was.pipeline) changed |= 1u << profile::kChProgram;
    if (now.units != was.units || memcmp(now.texture, was.texture, sizeof now.texture) != 0 ||
        now.sampler_calls != was.sampler_calls)
      changed |= 1u << profile::kChTexture;
    if (now.attributes != was.attributes || memcmp(now.attr, was.attr, sizeof now.attr) != 0)
      changed |= 1u << profile::kChFormat;
    if (now.uniform_sends != was.uniform_sends) changed |= 1u << profile::kChUniform;
    if (now.state_sends != was.state_sends) changed |= 1u << profile::kChState;
  }
  profile::DrawChanges& pc = profile::changes;
  ++pc.draws;
  ++pc.masks[changed];
  for (int i = 0; i < profile::kChanges; ++i)
    if (changed >> i & 1) ++pc.changed[i];
  if (changed == 0) {
    ++pc.none;
    if (d.primitive == pica::Primitive::kTriangles && was.primitive == pica::Primitive::kTriangles) {
      ++pc.mergeable;
      if (memcmp(now.addr, was.addr, sizeof now.addr) == 0) ++pc.same_arrays;
    }
  }
  seen_ = now;
  return changed;
}

}  // namespace pipeline

namespace pipeline {

bool Pipeline::write_instances(const Held& h, uint32_t* at_out) {
  // Instance i's c0-c95 at i * 1536 bytes of a range of the block's size, in a stream like the
  // vertex streams: written unsynchronized, never twice before the store is given up.
  const uint32_t per = pica::kFloatUniforms * 16, range = ubo_slots_ * per;
  if (ubo_ == 0) {
    glGenBuffers(1, &ubo_);
    glBindBuffer(GL_UNIFORM_BUFFER, ubo_);
    glBufferData(GL_UNIFORM_BUFFER, kUboBytes, nullptr, GL_STREAM_DRAW);
    ubo_end_ = 0;
  }
  glBindBuffer(GL_UNIFORM_BUFFER, ubo_);
  uint32_t at = (ubo_end_ + ubo_align_ - 1) / ubo_align_ * ubo_align_;
  if (uint64_t(at) + range > kUboBytes) {
    // kLeverDirect: the listed instanced draws read the store given up here. A hole's
    // (Slots) is written while the list runs: the calls before it are made already.
    if (!slots_on()) run_calls();
    glBufferData(GL_UNIFORM_BUFFER, kUboBytes, nullptr, GL_STREAM_DRAW);
    at = 0;
  }
  ubo_end_ = at + range;
  void* m = glMapBufferRange(GL_UNIFORM_BUFFER, GLintptr(at), GLsizeiptr(h.n * per),
                             GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                                 GL_MAP_UNSYNCHRONIZED_BIT);
  if (m == nullptr) return false;
  memcpy(m, h.c, size_t(h.n) * per);
  if (glUnmapBuffer(GL_UNIFORM_BUFFER) != GL_TRUE) return false;
  *at_out = at;
  return true;
}

bool Pipeline::join_slot(const pica::Gpu& gpu, const pica::Draw& d) {
  for (uint32_t i = nopen_; i-- > 0;) {
    Held& h = *pool_[open_[i]];
    if (!repeats(gpu, d, h)) continue;

    // Joined, the draw is drawn at the hole: before every draw listed after it. Those all
    // commute (a draw that does not closes every slot), and so does this one if the held one
    // does (the same registers); one that does not joins only a hole with nothing after it.
    if (gl_.draws() != h.listed && !h.commuting) break;
    if (h.n == 1) {
      // The variant: a linked program (a pending pair's is not taken), given at the hole the
      // values the held draw's program had when it was held (snapshot()).
      fshader::Program vp;
      if (h.program.linked == 0 || !find_variant(gpu, h, &vp) || vp.linked == 0) {
        // Never joined: it leaves the open slots, so that this draw's own takes its place.
        memmove(open_ + i, open_ + i + 1, (nopen_ - i - 1) * sizeof *open_);
        --nopen_;
        break;
      }
      h.variant = vp.id();
      h.variant_program = vp;
    }
    if (!targets_.redraw(gpu)) break;  // the buffers marked drawn into, as bind() would
    memcpy(h.c[h.n], gpu.vsh_floats(), sizeof h.c[0]);
    ++h.n;
    ++joined_;
    return true;
  }
  // Not joined: the open slots are parked until the draw is held (open_slot()).
  parked_ = nopen_, parked_at_ = closes_, nopen_ = 0;
  return false;
}

Pipeline::Held* Pipeline::open_slot(const pica::Gpu& gpu, const pica::Draw& d, bool commuting) {
  if (!gl_.on() || !ubo_ready()) return nullptr;
  if (npool_ == kPoolMax) run_calls();  // closes every slot
  // The parked slots open again when this draw commutes, nothing closed them since, and they
  // commute too (one that does not had nothing after its hole; now it would).
  uint32_t n = 0;
  if (commuting && parked_at_ == closes_)
    for (uint32_t i = 0; i < parked_; ++i)
      if (pool_[open_[i]]->commuting && pool_[open_[i]]->n < ubo_slots_) open_[n++] = open_[i];
  parked_ = 0;
  if (n == kSlots) {  // the oldest closes
    memmove(open_, open_ + 1, (kSlots - 1) * sizeof *open_);
    --n;
  }
  const uint32_t id = npool_++;
  if (pool_[id] == nullptr) {
    pool_[id] = static_cast<Held*>(calloc(1, sizeof(Held)));
    if (pool_[id] == nullptr) abort();
  }
  Held& h = *pool_[id];
  fill(h, gpu, d);
  h.commuting = commuting;
  gl_.hole(id);
  h.listed = gl_.draws();
  open_[n++] = id;
  nopen_ = n;
  return &h;
}

void Pipeline::snapshot(Held& h, const Sent& from) {
  if (h.snap == nullptr) {
    h.snap = static_cast<uint8_t*>(malloc(kUniforms + kUniformAt.at[kUniforms]));
    if (h.snap == nullptr) abort();
  }
  // Not c (the instances'), nor the lights' (a held draw has lighting off: draw()).
  for (int u = 0; u < kUniforms; ++u) {
    const bool take = from.have[u] && u != kUC && u != kULit && u != kULight && u != kUSpec &&
                      u != kULutD0 && u != kULutFr;
    h.snap[u] = take;
    if (take)
      memcpy(h.snap + kUniforms + kUniformAt.at[u], from.last + kUniformAt.at[u],
             kUniformAt.at[u + 1] - kUniformAt.at[u]);
  }
}

void Pipeline::hole(void* self, uint32_t id) { static_cast<Pipeline*>(self)->draw_hole(id); }

void Pipeline::draw_hole(uint32_t id) {
  const Held& h = *pool_[id];
  const uint64_t t0 = profile::on ? profile::now_ns() : 0;
  if (h.n == 1) {
    glDrawRangeElements(h.mode, 0, h.last, GLsizei(h.count), GL_UNSIGNED_SHORT,
                        reinterpret_cast<const void*>(uintptr_t(h.index_at)));
  } else {
    uint32_t at;
    if (!write_instances(h, &at)) {
      held_failed_ = true;
      return;
    }
    glBindBufferRange(GL_UNIFORM_BUFFER, vshader::kInstanceBinding, ubo_, GLintptr(at),
                      GLsizeiptr(ubo_slots_ * pica::kFloatUniforms * 16));
    // The variant in use for this call; then the held draw's program again, which the list
    // put in use before the hole (bind(): a linked program) and the calls after it expect.
    glUseProgram(h.variant_program.linked);
    // Its values: the held draw's program's (its record when the first repeat joined), but c,
    // which the instances read from the uniform buffer; then its own b and depth. Sent at once,
    // through the variant's record, which only holes send to under the lever.
    Sent& vs = sent(h.variant_program.linked);
    for (int u = 0; u < kUniforms; ++u)
      if (u != kUC && h.snap[u])
        set(vs, Uniform(u), h.snap + kUniforms + kUniformAt.at[u], calls::direct());
    const GLint bools = GLint(h.bools);
    const float depth[2] = {h.d.depth_scale, h.d.depth_offset};
    set(vs, kUB, &bools, calls::direct());
    set(vs, kUDepth, depth, calls::direct());
    // ASSUMPTION as issue_held(): GL draws the instances in order.
    glDrawElementsInstanced(h.mode, GLsizei(h.count), GL_UNSIGNED_SHORT,
                            reinterpret_cast<const void*>(uintptr_t(h.index_at)), GLsizei(h.n));
    glUseProgram(h.program.linked);
    ++instanced_calls_;
  }
  if (profile::on) {
    add_call_time(h.changed, profile::now_ns() - t0);
    profile::changes.joined += h.n - 1;
    if (h.n > 1) ++profile::changes.instanced;
  }
}

}  // namespace pipeline
