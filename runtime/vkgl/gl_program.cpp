// Shaders, programs, program pipelines, uniforms and program binaries. Nothing here but the drop
// of a shader module calls Vulkan, so a second thread may compile, link and save programs.
#include <stdio.h>
#include <string.h>

#include "state.h"

namespace vkgl {
namespace {

constexpr GLenum kBinaryFormat = 0x564B0001;  // ours: "VK", version 1
constexpr char kBinaryMagic[8] = {'V', 'K', 'G', 'L', 'P', 'R', 'G', '1'};
std::atomic<uint64_t> g_program_ids{0};

Shader* shader_of(Context& ctx, GLuint name) {
  Shader* s = objects.shaders.get(name);
  if (s == nullptr) ctx.set_error(GL_INVALID_VALUE);
  return s;
}
Program* program_of(Context& ctx, GLuint name) {
  Program* p = objects.programs.get(name);
  if (p == nullptr) ctx.set_error(GL_INVALID_VALUE);
  return p;
}

// What the draws keep of `p`: only a program the drawing thread drew has any.
void forget_drawn(Program* p) {
  if (!p->drawn) return;
  forget_program(p->id);
  for (StageData& s : p->stage)
    if (s.handle != VK_NULL_HANDLE) drop_shader(s.handle), s.handle = VK_NULL_HANDLE;
  p->drawn = false;
}

// Under objects.program_mu.
void shader_unused(GLuint name, Shader* s) {
  if (s->attached == 0 && s->deleted) {
    objects.shaders.remove(name);
    delete s;
  }
}

void destroy_program(Program* p) {
  for (const GLuint name : p->attached)
    if (Shader* s = objects.shaders.get(name)) {
      --s->attached;
      shader_unused(name, s);
    }
  objects.programs.remove(p->name);
  forget_drawn(p);
  delete p;
}

// Components of a value of `type`; 0 for a type that has no rule here.
uint32_t components(uint32_t type) {
  switch (type) {
    case GL_FLOAT:
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_BOOL: return 1;
    case GL_FLOAT_VEC2:
    case GL_INT_VEC2:
    case GL_UNSIGNED_INT_VEC2:
    case GL_BOOL_VEC2: return 2;
    case GL_FLOAT_VEC3:
    case GL_INT_VEC3:
    case GL_UNSIGNED_INT_VEC3:
    case GL_BOOL_VEC3: return 3;
    case GL_FLOAT_VEC4:
    case GL_INT_VEC4:
    case GL_UNSIGNED_INT_VEC4:
    case GL_BOOL_VEC4: return 4;
    default: return 0;
  }
}

// The stages' modules, taken by the program: shadows, locations and names.
void reflect(Program* p) {
  p->locations.clear();
  p->names.clear();
  memset(p->unit, 0, sizeof p->unit);
  for (int s = 0; s < 2; ++s) {
    StageData& d = p->stage[s];
    d.shadow.assign(d.present ? d.module.uniform_bytes : 0, 0);
    d.dirty = true, d.epoch = 0;
    if (!d.present) continue;
    if (d.module.uniform_bytes > kUniformRange)
      stop("glLinkProgram", "a block of uniforms of %u bytes", d.module.uniform_bytes);
    for (const Uniform& u : d.module.uniforms) {
      if (components(u.type) == 0) stop("glLinkProgram", "a uniform of type 0x%x", u.type);
      const Name* had = nullptr;
      for (const Name& n : p->names)
        if (n.name == u.name) had = &n;
      if (had != nullptr) {
        for (uint32_t e = 0; e < u.count && e < had->count; ++e)
          p->locations[size_t(had->location) + e].at[s] = int32_t(u.offset + e * u.stride);
        continue;
      }
      p->names.push_back({u.name, int32_t(p->locations.size()), u.count, u.array});
      for (uint32_t e = 0; e < u.count; ++e) {
        Location l = {{-1, -1}, u.type, u.stride, u.count - e, -1};
        l.at[s] = int32_t(u.offset + e * u.stride);
        p->locations.push_back(l);
      }
    }
    for (const Sampler& sm : d.module.samplers) {
      p->names.push_back({sm.name, int32_t(p->locations.size()), 1, false});
      p->locations.push_back({{-1, -1}, sm.type, 0, 1, int32_t(sm.binding)});
    }
  }
}

// What a link ends with, from the modules in p->stage. False with the log set.
bool link_modules(Program* p) {
  if (p->stage[0].present && p->stage[1].present) {
    std::vector<uint32_t> spirv;
    if (!join(p->stage[0].module, p->stage[1].module, &spirv, &p->log)) return false;
  }
  for (const auto& b : p->bound)
    for (const Variable& v : p->stage[0].module.inputs)
      if (v.name == b.first && v.location != b.second)
        stop("glBindAttribLocation", "that moves the attribute %s from location %u", b.first.c_str(),
             v.location);
  p->capture.clear();
  if (!p->varyings.empty()) {
    if (!p->stage[0].present) {
      p->log = "transform feedback without a vertex shader";
      return false;
    }
    std::vector<const char*> names;
    for (const std::string& n : p->varyings) names.push_back(n.c_str());
    if (!capture(p->stage[0].module, names.data(), uint32_t(names.size()), &p->capture, &p->log))
      return false;
    p->capture_stride = 0;
    for (const std::string& n : p->varyings) {
      if (n == "gl_Position") {
        p->capture_stride += 16;
        continue;
      }
      for (const Variable& v : p->stage[0].module.outputs)
        if (v.name == n) p->capture_stride += 4 * components(v.type);
    }
  }
  reflect(p);
  return true;
}

void relinked(Program* p) {
  forget_drawn(p);
  for (StageData& s : p->stage) s = StageData();
  p->id = ++g_program_ids;
  p->linked = false;
  p->log.clear();
  p->binary_bytes.clear();
  p->locations.clear();
  p->names.clear();
}

void make_binary(Program* p) {
  if (!p->binary_bytes.empty()) return;
  std::vector<uint8_t>& out = p->binary_bytes;
  out.insert(out.end(), kBinaryMagic, kBinaryMagic + 8);
  out.push_back(uint8_t(p->separable));
  out.push_back(uint8_t(p->stage[0].present | p->stage[1].present << 1));
  for (const StageData& s : p->stage)
    if (s.present) write(s.module, &out);
}

bool read_binary(Program* p, const uint8_t* bytes, size_t size) {
  if (size < 10 || memcmp(bytes, kBinaryMagic, 8) != 0 || bytes[8] > 1 || bytes[9] == 0 ||
      bytes[9] > 3)
    return false;
  size_t at = 10;
  for (int s = 0; s < 2; ++s) {
    if (!(bytes[9] >> s & 1)) continue;
    size_t used = 0;
    if (!read(bytes + at, size - at, &p->stage[s].module, &used)) return false;
    p->stage[s].present = true;
    at += used;
  }
  if (at != size) return false;
  p->separable = bytes[8] != 0;
  return true;
}

// The location of "name", "name[0]" or "name[i]", or -1.
GLint find_location(const Program* p, const char* name) {
  size_t length = strlen(name);
  uint32_t element = 0;
  bool indexed = false;
  if (length > 2 && name[length - 1] == ']') {
    size_t open = length - 1;
    while (open > 0 && name[open] != '[') --open;
    if (open == 0 || open + 2 > length - 1) return -1;
    for (size_t i = open + 1; i + 1 < length; ++i) {
      if (name[i] < '0' || name[i] > '9') return -1;
      element = element * 10 + uint32_t(name[i] - '0');
    }
    length = open;
    indexed = true;
  }
  for (const Name& n : p->names) {
    if (n.name.size() != length || memcmp(n.name.data(), name, length) != 0) continue;
    if (indexed && (!n.array || element >= n.count)) return -1;
    return n.location + GLint(element);
  }
  return -1;
}

enum class Source { kFloat, kInt };

// glUniform* and glProgramUniform*: `count` elements of `width` words each from `data`.
void set_uniform(Context& ctx, Program* p, GLint location, GLsizei count, uint32_t width,
                 Source source, const void* data) {
  if (location == -1) return;
  if (p == nullptr || !p->linked || location < 0 || size_t(location) >= p->locations.size() ||
      count < 0)
    return ctx.set_error(GL_INVALID_OPERATION);
  const Location l = p->locations[size_t(location)];
  if (l.sampler >= 0) {
    if (width != 1 || source != Source::kInt || count != 1)
      return ctx.set_error(GL_INVALID_OPERATION);
    const GLint unit = *static_cast<const GLint*>(data);
    if (unit < 0 || unit >= GLint(kUnits)) return ctx.set_error(GL_INVALID_VALUE);
    p->unit[l.sampler] = unit;
    return;
  }
  const bool is_float = l.type == GL_FLOAT || (l.type >= GL_FLOAT_VEC2 && l.type <= GL_FLOAT_VEC4);
  const bool is_bool = l.type == GL_BOOL || (l.type >= GL_BOOL_VEC2 && l.type <= GL_BOOL_VEC4);
  if (components(l.type) != width || (!is_bool && is_float != (source == Source::kFloat)))
    return ctx.set_error(GL_INVALID_OPERATION);
  if (is_bool && source == Source::kFloat) stop("glUniform", "of floats into a bool");
  const uint32_t n = uint32_t(count) < l.left ? uint32_t(count) : l.left;
  const uint32_t bytes = 4 * width;
  const uint8_t* from = static_cast<const uint8_t*>(data);
  for (int s = 0; s < 2; ++s) {
    if (l.at[s] < 0) continue;
    StageData& d = p->stage[s];
    uint8_t* to = d.shadow.data() + l.at[s];
    if (n == 1 || l.stride == bytes) {
      const size_t all = size_t(bytes) * n;
      if (memcmp(to, from, all) != 0) memcpy(to, from, all), d.dirty = true;
    } else {
      for (uint32_t e = 0; e < n; ++e, to += l.stride)
        if (memcmp(to, from + size_t(e) * bytes, bytes) != 0)
          memcpy(to, from + size_t(e) * bytes, bytes), d.dirty = true;
    }
  }
}

// The program glUniform* writes: the one in use.
void set_current(GLint location, GLsizei count, uint32_t width, Source source, const void* data) {
  Context& ctx = context("glUniform");
  if (ctx.program_held == nullptr) {
    if (ctx.pipeline != 0) stop("glUniform", "with a program pipeline and no program in use");
    return ctx.set_error(GL_INVALID_OPERATION);
  }
  set_uniform(ctx, ctx.program_held, location, count, width, source, data);
}

void set_named(GLuint program, GLint location, GLsizei count, uint32_t width, Source source,
               const void* data) {
  Context& ctx = context("glProgramUniform");
  set_uniform(ctx, objects.programs.get(program), location, count, width, source, data);
}

// The bytes of one element at `location`, from the stage that has it.
const uint8_t* uniform_at(Context& ctx, GLuint program, GLint location, uint32_t* width,
                          bool* is_float, int32_t* unit) {
  const Program* p = objects.programs.get(program);
  if (p == nullptr || !p->linked || location < 0 || size_t(location) >= p->locations.size()) {
    ctx.set_error(GL_INVALID_OPERATION);
    return nullptr;
  }
  const Location& l = p->locations[size_t(location)];
  if (l.sampler >= 0) {
    *width = 1, *is_float = false, *unit = p->unit[l.sampler];
    return reinterpret_cast<const uint8_t*>(unit);
  }
  *width = components(l.type);
  *is_float = l.type == GL_FLOAT || (l.type >= GL_FLOAT_VEC2 && l.type <= GL_FLOAT_VEC4);
  const int s = l.at[0] >= 0 ? 0 : 1;
  return p->stage[s].shadow.data() + l.at[s];
}

void copy_log(const std::string& log, GLsizei size, GLsizei* length, GLchar* out) {
  size_t n = 0;
  if (size > 0) {
    n = log.size() < size_t(size) - 1 ? log.size() : size_t(size) - 1;
    memcpy(out, log.data(), n);
    out[n] = '\0';
  }
  if (length != nullptr) *length = GLsizei(n);
}

void use_stage(ProgramPipeline* pp, int s, GLuint name) {
  if (pp->stage[s] == name) return;
  if (Program* made = objects.programs.get(name)) ++made->refs;
  if (Program* had = objects.programs.get(pp->stage[s])) program_release(had);
  pp->stage[s] = name;
  pp->validated = false;
}

}  // namespace

void program_release(Program* p) {
  std::lock_guard<std::mutex> lock(objects.program_mu);
  if (--p->refs == 0 && p->deleted) destroy_program(p);
}

}  // namespace vkgl

using namespace vkgl;

GLuint glCreateShader(GLenum type) {
  context("glCreateShader");
  if (type != GL_VERTEX_SHADER && type != GL_FRAGMENT_SHADER) stop("glCreateShader", "0x%x", type);
  Shader* s = new Shader;
  s->type = type;
  return objects.shaders.add(s);
}

void glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string,
                    const GLint* length) {
  VKGL_CTX();
  Shader* s = shader_of(ctx, shader);
  if (s == nullptr) return;
  s->source.clear();
  for (GLsizei i = 0; i < count; ++i) {
    if (length != nullptr && length[i] >= 0) s->source.append(string[i], size_t(length[i]));
    else s->source.append(string[i]);
  }
}

void glCompileShader(GLuint shader) {
  VKGL_CTX();
  Shader* s = shader_of(ctx, shader);
  if (s == nullptr) return;
  s->log.clear();
  s->module = Module();
  s->compiled = compile(s->type == GL_VERTEX_SHADER ? Stage::kVertex : Stage::kFragment,
                        s->source.c_str(), &s->module, &s->log);
}

void glGetShaderiv(GLuint shader, GLenum pname, GLint* params) {
  VKGL_CTX();
  Shader* s = shader_of(ctx, shader);
  if (s == nullptr) return;
  switch (pname) {
    case GL_COMPILE_STATUS: *params = s->compiled; break;
    case GL_SHADER_SOURCE_LENGTH:
      *params = s->source.empty() ? 0 : GLint(s->source.size()) + 1;
      break;
    case GL_INFO_LOG_LENGTH: *params = s->log.empty() ? 0 : GLint(s->log.size()) + 1; break;
    case GL_DELETE_STATUS: *params = s->deleted; break;
    case GL_SHADER_TYPE: *params = GLint(s->type); break;
    default: stop("glGetShaderiv", "0x%x", pname);
  }
}
void glGetShaderSource(GLuint shader, GLsizei size, GLsizei* length, GLchar* source) {
  VKGL_CTX();
  if (Shader* s = shader_of(ctx, shader)) copy_log(s->source, size, length, source);
}
void glGetShaderInfoLog(GLuint shader, GLsizei size, GLsizei* length, GLchar* log) {
  VKGL_CTX();
  if (Shader* s = shader_of(ctx, shader)) copy_log(s->log, size, length, log);
}
void glDeleteShader(GLuint shader) {
  VKGL_CTX();
  if (shader == 0) return;
  Shader* s = shader_of(ctx, shader);
  if (s == nullptr) return;
  std::lock_guard<std::mutex> lock(objects.program_mu);
  s->deleted = true;
  shader_unused(shader, s);
}

GLuint glCreateProgram() {
  context("glCreateProgram");
  Program* p = new Program;
  p->id = ++g_program_ids;
  std::lock_guard<std::mutex> lock(objects.program_mu);
  p->name = objects.programs.add(p);
  return p->name;
}
GLboolean glIsProgram(GLuint program) { return objects.programs.get(program) != nullptr; }
void glDeleteProgram(GLuint program) {
  VKGL_CTX();
  if (program == 0) return;
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  std::lock_guard<std::mutex> lock(objects.program_mu);
  p->deleted = true;
  if (p->refs == 0) destroy_program(p);
}
void glAttachShader(GLuint program, GLuint shader) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  Shader* s = shader_of(ctx, shader);
  if (p == nullptr || s == nullptr) return;
  std::lock_guard<std::mutex> lock(objects.program_mu);
  for (const GLuint had : p->attached)
    if (had == shader) return ctx.set_error(GL_INVALID_OPERATION);
  p->attached.push_back(shader);
  ++s->attached;
}
void glDetachShader(GLuint program, GLuint shader) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  Shader* s = shader_of(ctx, shader);
  if (p == nullptr || s == nullptr) return;
  std::lock_guard<std::mutex> lock(objects.program_mu);
  for (size_t i = 0; i < p->attached.size(); ++i)
    if (p->attached[i] == shader) {
      p->attached.erase(p->attached.begin() + long(i));
      --s->attached;
      shader_unused(shader, s);
      return;
    }
  ctx.set_error(GL_INVALID_OPERATION);
}
void glProgramParameteri(GLuint program, GLenum pname, GLint value) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  if (pname == GL_PROGRAM_SEPARABLE) p->separable = value != 0;
  else if (pname == GL_PROGRAM_BINARY_RETRIEVABLE_HINT) p->retrievable = value != 0;
  else ctx.set_error(GL_INVALID_ENUM);
}
void glBindAttribLocation(GLuint program, GLuint index, const GLchar* name) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p != nullptr) p->bound.emplace_back(name, index);
}
void glTransformFeedbackVaryings(GLuint program, GLsizei count, const GLchar* const* varyings,
                                 GLenum mode) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  if (mode != GL_INTERLEAVED_ATTRIBS) stop("glTransformFeedbackVaryings", "mode 0x%x", mode);
  p->varyings.assign(varyings, varyings + count);
}

void glLinkProgram(GLuint program) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  relinked(p);
  int stages = 0;
  for (const GLuint name : p->attached) {
    const Shader* s = objects.shaders.get(name);
    if (s == nullptr || !s->compiled) {
      p->log = "an attached shader is not compiled";
      return;
    }
    StageData& d = p->stage[s->type == GL_FRAGMENT_SHADER];
    if (d.present) {
      p->log = "two shaders of one stage";
      return;
    }
    d.present = true, d.module = s->module;
    ++stages;
  }
  if (stages == 0 || (!p->separable && stages != 2)) {
    p->log = "a program that is not separable needs a vertex and a fragment shader";
    return;
  }
  p->linked = link_modules(p);
}

void glGetProgramiv(GLuint program, GLenum pname, GLint* params) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  switch (pname) {
    case GL_LINK_STATUS: *params = p->linked; break;
    case GL_PROGRAM_SEPARABLE: *params = p->separable; break;
    case GL_PROGRAM_BINARY_RETRIEVABLE_HINT: *params = p->retrievable; break;
    case GL_DELETE_STATUS: *params = p->deleted; break;
    case GL_ATTACHED_SHADERS: *params = GLint(p->attached.size()); break;
    case GL_INFO_LOG_LENGTH: *params = p->log.empty() ? 0 : GLint(p->log.size()) + 1; break;
    case GL_PROGRAM_BINARY_LENGTH:
      if (p->linked) make_binary(p);
      *params = p->linked ? GLint(p->binary_bytes.size()) : 0;
      break;
    default: stop("glGetProgramiv", "0x%x", pname);
  }
}
void glGetProgramInfoLog(GLuint program, GLsizei size, GLsizei* length, GLchar* log) {
  VKGL_CTX();
  if (Program* p = program_of(ctx, program)) copy_log(p->log, size, length, log);
}

void glGetProgramBinary(GLuint program, GLsizei size, GLsizei* length, GLenum* format,
                        void* binary) {
  VKGL_CTX();
  if (length != nullptr) *length = 0;
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  if (!p->linked) return ctx.set_error(GL_INVALID_OPERATION);
  make_binary(p);
  if (size < GLsizei(p->binary_bytes.size())) return ctx.set_error(GL_INVALID_OPERATION);
  memcpy(binary, p->binary_bytes.data(), p->binary_bytes.size());
  if (length != nullptr) *length = GLsizei(p->binary_bytes.size());
  *format = kBinaryFormat;
}
void glProgramBinary(GLuint program, GLenum format, const void* binary, GLsizei length) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return;
  relinked(p);
  if (format != kBinaryFormat) return ctx.set_error(GL_INVALID_ENUM);
  // Bytes this version did not write leave the program unlinked, with no error.
  p->linked = length > 0 &&
              read_binary(p, static_cast<const uint8_t*>(binary), size_t(length)) &&
              link_modules(p);
}

GLint glGetUniformLocation(GLuint program, const GLchar* name) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return -1;
  if (!p->linked) return ctx.set_error(GL_INVALID_OPERATION), -1;
  return find_location(p, name);
}
GLint glGetAttribLocation(GLuint program, const GLchar* name) {
  VKGL_CTX();
  Program* p = program_of(ctx, program);
  if (p == nullptr) return -1;
  if (!p->linked) return ctx.set_error(GL_INVALID_OPERATION), -1;
  for (const Variable& v : p->stage[0].module.inputs)
    if (v.name == name) return GLint(v.location);
  return -1;
}

void glUniform1f(GLint loc, GLfloat v) { set_current(loc, 1, 1, Source::kFloat, &v); }
void glUniform2f(GLint loc, GLfloat a, GLfloat b) {
  const GLfloat v[2] = {a, b};
  set_current(loc, 1, 2, Source::kFloat, v);
}
void glUniform1i(GLint loc, GLint v) { set_current(loc, 1, 1, Source::kInt, &v); }
void glUniform2i(GLint loc, GLint a, GLint b) {
  const GLint v[2] = {a, b};
  set_current(loc, 1, 2, Source::kInt, v);
}
void glUniform4i(GLint loc, GLint a, GLint b, GLint c, GLint d) {
  const GLint v[4] = {a, b, c, d};
  set_current(loc, 1, 4, Source::kInt, v);
}
void glUniform1fv(GLint loc, GLsizei n, const GLfloat* v) {
  set_current(loc, n, 1, Source::kFloat, v);
}
void glUniform4fv(GLint loc, GLsizei n, const GLfloat* v) {
  set_current(loc, n, 4, Source::kFloat, v);
}
void glProgramUniform1f(GLuint p, GLint loc, GLfloat v) {
  set_named(p, loc, 1, 1, Source::kFloat, &v);
}
void glProgramUniform2f(GLuint p, GLint loc, GLfloat a, GLfloat b) {
  const GLfloat v[2] = {a, b};
  set_named(p, loc, 1, 2, Source::kFloat, v);
}
void glProgramUniform1i(GLuint p, GLint loc, GLint v) {
  set_named(p, loc, 1, 1, Source::kInt, &v);
}
void glProgramUniform1fv(GLuint p, GLint loc, GLsizei n, const GLfloat* v) {
  set_named(p, loc, n, 1, Source::kFloat, v);
}
void glProgramUniform4fv(GLuint p, GLint loc, GLsizei n, const GLfloat* v) {
  set_named(p, loc, n, 4, Source::kFloat, v);
}

void glGetUniformfv(GLuint program, GLint location, GLfloat* params) {
  VKGL_CTX();
  uint32_t width;
  bool is_float;
  int32_t unit;
  const uint8_t* at = uniform_at(ctx, program, location, &width, &is_float, &unit);
  for (uint32_t i = 0; at != nullptr && i < width; ++i) {
    if (is_float) {
      memcpy(params + i, at + 4 * i, 4);
    } else {
      GLint v;
      memcpy(&v, at + 4 * i, 4);
      params[i] = GLfloat(v);
    }
  }
}
void glGetUniformiv(GLuint program, GLint location, GLint* params) {
  VKGL_CTX();
  uint32_t width;
  bool is_float;
  int32_t unit;
  const uint8_t* at = uniform_at(ctx, program, location, &width, &is_float, &unit);
  for (uint32_t i = 0; at != nullptr && i < width; ++i) {
    if (is_float) {
      GLfloat v;
      memcpy(&v, at + 4 * i, 4);
      params[i] = GLint(v);
    } else {
      memcpy(params + i, at + 4 * i, 4);
    }
  }
}

void glUseProgram(GLuint program) {
  VKGL_CTX();
  if (program == ctx.program) return;
  Program* p = nullptr;
  if (program != 0) {
    p = program_of(ctx, program);
    if (p == nullptr) return;
    if (!p->linked) return ctx.set_error(GL_INVALID_OPERATION);
  }
  if (ctx.tf_active) return ctx.set_error(GL_INVALID_OPERATION);
  if (p != nullptr) {
    std::lock_guard<std::mutex> lock(objects.program_mu);
    ++p->refs;
  }
  if (ctx.program_held != nullptr) program_release(ctx.program_held);
  ctx.program = program, ctx.program_held = p;
}

void glGenProgramPipelines(GLsizei n, GLuint* pipelines) {
  for (GLsizei i = 0; i < n; ++i) pipelines[i] = objects.pipelines.add(new ProgramPipeline);
}
void glDeleteProgramPipelines(GLsizei n, const GLuint* pipelines) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    ProgramPipeline* pp = objects.pipelines.get(pipelines[i]);
    if (pp == nullptr) continue;
    if (ctx.pipeline == pipelines[i]) ctx.pipeline = 0;
    use_stage(pp, 0, 0);
    use_stage(pp, 1, 0);
    objects.pipelines.remove(pipelines[i]);
    delete pp;
  }
}
void glBindProgramPipeline(GLuint pipeline) {
  VKGL_CTX();
  if (pipeline != 0 && objects.pipelines.get(pipeline) == nullptr)
    return ctx.set_error(GL_INVALID_OPERATION);
  ctx.pipeline = pipeline;
}
void glUseProgramStages(GLuint pipeline, GLbitfield stages, GLuint program) {
  VKGL_CTX();
  ProgramPipeline* pp = objects.pipelines.get(pipeline);
  if (pp == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
  if (stages & ~(GL_VERTEX_SHADER_BIT | GL_FRAGMENT_SHADER_BIT))
    stop("glUseProgramStages", "stages 0x%x", stages);
  Program* p = nullptr;
  if (program != 0) {
    p = program_of(ctx, program);
    if (p == nullptr) return;
    if (!p->linked || !p->separable) return ctx.set_error(GL_INVALID_OPERATION);
  }
  for (int s = 0; s < 2; ++s)
    if (stages & (s == 0 ? GL_VERTEX_SHADER_BIT : GL_FRAGMENT_SHADER_BIT))
      use_stage(pp, s, p != nullptr && p->stage[s].present ? program : 0);
}
void glValidateProgramPipeline(GLuint pipeline) {
  VKGL_CTX();
  ProgramPipeline* pp = objects.pipelines.get(pipeline);
  if (pp == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
  pp->log.clear();
  const Program* v = objects.programs.get(pp->stage[0]);
  const Program* f = objects.programs.get(pp->stage[1]);
  std::vector<uint32_t> spirv;
  pp->validated = false;
  if (v == nullptr || f == nullptr) pp->log = "a stage is missing";
  else pp->validated = join(v->stage[0].module, f->stage[1].module, &spirv, &pp->log);
}
void glGetProgramPipelineiv(GLuint pipeline, GLenum pname, GLint* params) {
  VKGL_CTX();
  ProgramPipeline* pp = objects.pipelines.get(pipeline);
  if (pp == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
  if (pname == GL_VALIDATE_STATUS) *params = pp->validated;
  else if (pname == GL_INFO_LOG_LENGTH)
    *params = pp->log.empty() ? 0 : GLint(pp->log.size()) + 1;
  else if (pname == GL_VERTEX_SHADER) *params = GLint(pp->stage[0]);
  else if (pname == GL_FRAGMENT_SHADER) *params = GLint(pp->stage[1]);
  else stop("glGetProgramPipelineiv", "0x%x", pname);
}
void glGetProgramPipelineInfoLog(GLuint pipeline, GLsizei size, GLsizei* length, GLchar* log) {
  VKGL_CTX();
  ProgramPipeline* pp = objects.pipelines.get(pipeline);
  if (pp == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
  copy_log(pp->log, size, length, log);
}
