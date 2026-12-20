// The draws' GL calls, at once or listed (calls.h).
#include "calls.h"

#include <GLES3/gl32.h>
#include "glcompat.h"
#include <stdlib.h>
#include <string.h>

namespace calls {
namespace {

enum Op : uint32_t {
  kEnable, kDisable, kEnablei, kDisablei, kViewport, kFrontFace, kCullFace, kDepthFunc,
  kDepthMask, kColourMask, kColourMaski, kBlendFunc, kBlendEq, kBlendColour, kUseProgram,
  kBindPipeline, kUniform, kActiveTexture, kBindTexture, kBindSampler, kSamplerI, kSamplerF,
  kSamplerFv, kBindBuffer, kBindBufferRange, kAttrib4fv, kAttribPointer, kEnableArray, kDisableArray,
  kDrawRange, kDrawInstanced, kHole
};

uint32_t bits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}
float real(uint32_t u) {
  float f;
  memcpy(&f, &u, 4);
  return f;
}
const void* offset(uint32_t at) { return reinterpret_cast<const void*>(uintptr_t(at)); }

}  // namespace

Log::~Log() { free(w_); }

Log& direct() {
  static Log log;  // never turned on
  return log;
}

uint32_t* Log::put(uint32_t words) {
  if (n_ + words > cap_) {
    uint32_t cap = cap_ != 0 ? 2 * cap_ : 1u << 14;
    while (cap < n_ + words) cap *= 2;
    w_ = static_cast<uint32_t*>(realloc(w_, size_t(cap) * 4));
    if (w_ == nullptr) abort();
    cap_ = cap;
  }
  uint32_t* p = w_ + n_;
  n_ += words;
  return p;
}

#define LIST(op, words) \
  uint32_t* p = put(words); \
  p[0] = op

void Log::enable(uint32_t cap) {
  if (!on_) return glEnable(cap);
  LIST(kEnable, 2);
  p[1] = cap;
}
void Log::disable(uint32_t cap) {
  if (!on_) return glDisable(cap);
  LIST(kDisable, 2);
  p[1] = cap;
}
void Log::enablei(uint32_t cap, uint32_t index) {
  if (!on_) return glcompat::enablei(cap, index);
  LIST(kEnablei, 3);
  p[1] = cap, p[2] = index;
}
void Log::disablei(uint32_t cap, uint32_t index) {
  if (!on_) return glcompat::disablei(cap, index);
  LIST(kDisablei, 3);
  p[1] = cap, p[2] = index;
}
void Log::viewport(int32_t x, int32_t y, int32_t w, int32_t h) {
  if (!on_) return glViewport(x, y, w, h);
  LIST(kViewport, 5);
  p[1] = uint32_t(x), p[2] = uint32_t(y), p[3] = uint32_t(w), p[4] = uint32_t(h);
}
void Log::front_face(uint32_t mode) {
  if (!on_) return glFrontFace(mode);
  LIST(kFrontFace, 2);
  p[1] = mode;
}
void Log::cull_face(uint32_t mode) {
  if (!on_) return glCullFace(mode);
  LIST(kCullFace, 2);
  p[1] = mode;
}
void Log::depth_func(uint32_t func) {
  if (!on_) return glDepthFunc(func);
  LIST(kDepthFunc, 2);
  p[1] = func;
}
void Log::depth_mask(bool on) {
  if (!on_) return glDepthMask(on ? GL_TRUE : GL_FALSE);
  LIST(kDepthMask, 2);
  p[1] = on;
}
void Log::colour_mask(bool r, bool g, bool b, bool a) {
  if (!on_) return glColorMask(r, g, b, a);
  LIST(kColourMask, 5);
  p[1] = r, p[2] = g, p[3] = b, p[4] = a;
}
void Log::colour_maski(uint32_t index, bool r, bool g, bool b, bool a) {
  if (!on_) return glcompat::colour_maski(index, r, g, b, a);
  LIST(kColourMaski, 6);
  p[1] = index, p[2] = r, p[3] = g, p[4] = b, p[5] = a;
}
void Log::blend_func_separate(uint32_t src_rgb, uint32_t dst_rgb, uint32_t src_a, uint32_t dst_a) {
  if (!on_) return glBlendFuncSeparate(src_rgb, dst_rgb, src_a, dst_a);
  LIST(kBlendFunc, 5);
  p[1] = src_rgb, p[2] = dst_rgb, p[3] = src_a, p[4] = dst_a;
}
void Log::blend_equation_separate(uint32_t rgb, uint32_t alpha) {
  if (!on_) return glBlendEquationSeparate(rgb, alpha);
  LIST(kBlendEq, 3);
  p[1] = rgb, p[2] = alpha;
}
void Log::blend_colour(const float c[4]) {
  if (!on_) return glBlendColor(c[0], c[1], c[2], c[3]);
  LIST(kBlendColour, 5);
  for (int i = 0; i < 4; ++i) p[1 + i] = bits(c[i]);
}
void Log::use_program(uint32_t program) {
  if (!on_) return glUseProgram(program);
  LIST(kUseProgram, 2);
  p[1] = program;
}
void Log::bind_program_pipeline(uint32_t pipeline) {
  if (!on_) return glBindProgramPipeline(pipeline);
  LIST(kBindPipeline, 2);
  p[1] = pipeline;
}

namespace {
void uniform(uint32_t kind, GLuint program, GLint loc, GLsizei count, const void* value) {
  const float* f = static_cast<const float*>(value);
  switch (kind) {
    case Log::kVec4: glProgramUniform4fv(program, loc, count, f); break;
    case Log::kInt: {
      GLint i;
      memcpy(&i, value, 4);
      glProgramUniform1i(program, loc, i);
      break;
    }
    case Log::kVec2: glProgramUniform2f(program, loc, f[0], f[1]); break;
    case Log::kFloat: glProgramUniform1f(program, loc, f[0]); break;
    case Log::kFloats: glProgramUniform1fv(program, loc, count, f); break;
  }
}
}  // namespace

void Log::program_uniform(Uniform kind, uint32_t program, int32_t loc, uint32_t count,
                          const void* value, uint32_t words) {
  if (!on_) return uniform(kind, program, loc, GLsizei(count), value);
  LIST(kUniform, 6 + words);
  p[1] = kind, p[2] = program, p[3] = uint32_t(loc), p[4] = count, p[5] = words;
  memcpy(p + 6, value, size_t(words) * 4);
}
void Log::active_texture(uint32_t unit) {
  if (!on_) return glActiveTexture(unit);
  LIST(kActiveTexture, 2);
  p[1] = unit;
}
void Log::bind_texture(uint32_t target, uint32_t texture) {
  if (!on_) return glBindTexture(target, texture);
  LIST(kBindTexture, 3);
  p[1] = target, p[2] = texture;
}
void Log::bind_sampler(uint32_t unit, uint32_t sampler) {
  if (!on_) return glBindSampler(unit, sampler);
  LIST(kBindSampler, 3);
  p[1] = unit, p[2] = sampler;
}
void Log::sampler_parameteri(uint32_t sampler, uint32_t pname, int32_t value) {
  if (!on_) return glSamplerParameteri(sampler, pname, value);
  LIST(kSamplerI, 4);
  p[1] = sampler, p[2] = pname, p[3] = uint32_t(value);
}
void Log::sampler_parameterf(uint32_t sampler, uint32_t pname, float value) {
  if (!on_) return glSamplerParameterf(sampler, pname, value);
  LIST(kSamplerF, 4);
  p[1] = sampler, p[2] = pname, p[3] = bits(value);
}
void Log::sampler_parameterfv(uint32_t sampler, uint32_t pname, const float value[4]) {
  if (!on_) return glSamplerParameterfv(sampler, pname, value);
  LIST(kSamplerFv, 7);
  p[1] = sampler, p[2] = pname;
  for (int i = 0; i < 4; ++i) p[3 + i] = bits(value[i]);
}
void Log::bind_buffer(uint32_t target, uint32_t buffer) {
  if (!on_) return glBindBuffer(target, buffer);
  LIST(kBindBuffer, 3);
  p[1] = target, p[2] = buffer;
}
void Log::bind_buffer_range(uint32_t target, uint32_t index, uint32_t buffer, uint32_t offset,
                            uint32_t size) {
  if (!on_) return glBindBufferRange(target, index, buffer, GLintptr(offset), GLsizeiptr(size));
  LIST(kBindBufferRange, 6);
  p[1] = target, p[2] = index, p[3] = buffer, p[4] = offset, p[5] = size;
}
void Log::vertex_attrib4fv(uint32_t index, const float v[4]) {
  if (!on_) return glVertexAttrib4fv(index, v);
  LIST(kAttrib4fv, 6);
  p[1] = index;
  for (int i = 0; i < 4; ++i) p[2 + i] = bits(v[i]);
}
void Log::vertex_attrib_pointer(uint32_t index, int32_t size, uint32_t type, int32_t stride,
                                uint32_t at) {
  if (!on_) return glVertexAttribPointer(index, size, type, GL_FALSE, stride, offset(at));
  LIST(kAttribPointer, 6);
  p[1] = index, p[2] = uint32_t(size), p[3] = type, p[4] = uint32_t(stride), p[5] = at;
}
void Log::enable_vertex_attrib_array(uint32_t index) {
  if (!on_) return glEnableVertexAttribArray(index);
  LIST(kEnableArray, 2);
  p[1] = index;
}
void Log::disable_vertex_attrib_array(uint32_t index) {
  if (!on_) return glDisableVertexAttribArray(index);
  LIST(kDisableArray, 2);
  p[1] = index;
}
void Log::draw_range_elements(uint32_t mode, uint32_t start, uint32_t end, int32_t count,
                              uint32_t type, uint32_t at) {
  if (!on_) return glDrawRangeElements(mode, start, end, count, type, offset(at));
  LIST(kDrawRange, 7);
  p[1] = mode, p[2] = start, p[3] = end, p[4] = uint32_t(count), p[5] = type, p[6] = at;
  ++draws_;
}
void Log::draw_elements_instanced(uint32_t mode, int32_t count, uint32_t type, uint32_t at,
                                  int32_t instances) {
  if (!on_) return glDrawElementsInstanced(mode, count, type, offset(at), instances);
  LIST(kDrawInstanced, 6);
  p[1] = mode, p[2] = uint32_t(count), p[3] = type, p[4] = at, p[5] = uint32_t(instances);
  ++draws_;
}

void Log::hole(uint32_t id) {
  if (!on_) return hole_(hole_self_, id);
  LIST(kHole, 2);
  p[1] = id;
  ++draws_;
}

#undef LIST

uint32_t Log::run() {
  const uint32_t* p = w_;
  const uint32_t* const end = w_ + n_;
  while (p < end) {
    switch (p[0]) {
      case kEnable: glEnable(p[1]); p += 2; break;
      case kDisable: glDisable(p[1]); p += 2; break;
      case kEnablei: glcompat::enablei(p[1], p[2]); p += 3; break;
      case kDisablei: glcompat::disablei(p[1], p[2]); p += 3; break;
      case kViewport:
        glViewport(GLint(p[1]), GLint(p[2]), GLsizei(p[3]), GLsizei(p[4]));
        p += 5;
        break;
      case kFrontFace: glFrontFace(p[1]); p += 2; break;
      case kCullFace: glCullFace(p[1]); p += 2; break;
      case kDepthFunc: glDepthFunc(p[1]); p += 2; break;
      case kDepthMask: glDepthMask(p[1] ? GL_TRUE : GL_FALSE); p += 2; break;
      case kColourMask:
        glColorMask(GLboolean(p[1]), GLboolean(p[2]), GLboolean(p[3]), GLboolean(p[4]));
        p += 5;
        break;
      case kColourMaski:
        glcompat::colour_maski(p[1], p[2] != 0, p[3] != 0, p[4] != 0, p[5] != 0);
        p += 6;
        break;
      case kBlendFunc: glBlendFuncSeparate(p[1], p[2], p[3], p[4]); p += 5; break;
      case kBlendEq: glBlendEquationSeparate(p[1], p[2]); p += 3; break;
      case kBlendColour:
        glBlendColor(real(p[1]), real(p[2]), real(p[3]), real(p[4]));
        p += 5;
        break;
      case kUseProgram: glUseProgram(p[1]); p += 2; break;
      case kBindPipeline: glBindProgramPipeline(p[1]); p += 2; break;
      case kUniform:
        uniform(p[1], p[2], GLint(p[3]), GLsizei(p[4]), p + 6);
        p += 6 + p[5];
        break;
      case kActiveTexture: glActiveTexture(p[1]); p += 2; break;
      case kBindTexture: glBindTexture(p[1], p[2]); p += 3; break;
      case kBindSampler: glBindSampler(p[1], p[2]); p += 3; break;
      case kSamplerI: glSamplerParameteri(p[1], p[2], GLint(p[3])); p += 4; break;
      case kSamplerF: glSamplerParameterf(p[1], p[2], real(p[3])); p += 4; break;
      case kSamplerFv: {
        const float v[4] = {real(p[3]), real(p[4]), real(p[5]), real(p[6])};
        glSamplerParameterfv(p[1], p[2], v);
        p += 7;
        break;
      }
      case kBindBuffer: glBindBuffer(p[1], p[2]); p += 3; break;
      case kBindBufferRange:
        glBindBufferRange(p[1], p[2], p[3], GLintptr(p[4]), GLsizeiptr(p[5]));
        p += 6;
        break;
      case kAttrib4fv: {
        const float v[4] = {real(p[2]), real(p[3]), real(p[4]), real(p[5])};
        glVertexAttrib4fv(p[1], v);
        p += 6;
        break;
      }
      case kAttribPointer:
        glVertexAttribPointer(p[1], GLint(p[2]), p[3], GL_FALSE, GLsizei(p[4]), offset(p[5]));
        p += 6;
        break;
      case kEnableArray: glEnableVertexAttribArray(p[1]); p += 2; break;
      case kDisableArray: glDisableVertexAttribArray(p[1]); p += 2; break;
      case kDrawRange:
        glDrawRangeElements(p[1], p[2], p[3], GLsizei(p[4]), p[5], offset(p[6]));
        p += 7;
        break;
      case kDrawInstanced:
        glDrawElementsInstanced(p[1], GLsizei(p[2]), p[3], offset(p[4]), GLsizei(p[5]));
        p += 6;
        break;
      case kHole: hole_(hole_self_, p[1]); p += 2; break;
      default: abort();  // ours: an op put() wrote and run() does not know
    }
  }
  const uint32_t draws = draws_;
  n_ = 0, draws_ = 0;
  return draws;
}

}  // namespace calls
