// The replay's vertex shaders (vshader.h).
#include "vshader.h"

#include <GLES3/gl32.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "profile.h"

namespace vshader {

Cache::~Cache() {
  for (uint32_t i = 0; i < n_; ++i)
    if (!entries_[i].alias) glDeleteShader(entries_[i].shader);
  free(entries_);
}

uint32_t instance_slots(uint32_t* align) {
  GLint max_block = 0, a = 0;
  glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &max_block);
  glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &a);
  uint32_t slots = max_block > 0 ? uint32_t(max_block) / (pica::kFloatUniforms * 16) : 0;
  if (slots > kMaxInstances) slots = kMaxInstances;
  if (slots < 2 || a <= 0 || glGetError() != GL_NO_ERROR) return 0;
  if (align != nullptr) *align = uint32_t(a);
  return slots;
}

char* instanced_source(const char* source, uint32_t instances) {
  static const char kUniform[] = "uniform vec4 c[96];\n";
  static const char kMain[] = "void main() {\n";
  const char* u = strstr(source, kUniform);
  const char* m = u != nullptr ? strstr(u, kMain) : nullptr;
  if (u == nullptr || m == nullptr || instances == 0) return nullptr;
  char block[160];
  snprintf(block, sizeof block,
           "layout(std140, binding = %u) uniform pica_cb { vec4 pica_cs[%u]; };\nint pica_ci;\n",
           kInstanceBinding, instances * pica::kFloatUniforms);
  static const char kFirst[] = "  pica_ci = gl_InstanceID * 96;\n";
  static const char kRead[] = "pica_cs[pica_ci + ";
  // Each c[ is replaced by kRead: at most (length / 2) of them.
  const size_t n = strlen(source);
  char* out = static_cast<char*>(malloc(n + strlen(block) + sizeof kFirst + (n / 2) * sizeof kRead));
  if (out == nullptr) return nullptr;
  char* o = out;
  for (const char* p = source; *p != '\0';) {
    if (p == u) {
      o += sprintf(o, "%s", block);
      p += sizeof kUniform - 1;
    } else if (p == m) {
      o += sprintf(o, "%s%s", kMain, kFirst);
      p += sizeof kMain - 1;
    } else if (p[0] == 'c' && p[1] == '[' &&
               (p == source || !(isalnum(uint8_t(p[-1])) || p[-1] == '_'))) {
      o += sprintf(o, "%s", kRead);  // the identifier c, indexed
      p += 2;
    } else {
      *o++ = *p++;
    }
  }
  *o = '\0';
  return out;
}

uint32_t Cache::get(const pica::Gpu& gpu, const pica::VshConfig& v, uint32_t* shader,
                    uint32_t* inputs, uint32_t instances) {
  // The key: 64-bit FNV-1a over the program hash and what else the source is made from (the
  // entry point, the outputs, the position's place and the integer uniforms the loop bounds are
  // baked from); the float and bool uniforms are set per draw.
  uint64_t key = 0xCBF29CE484222325u;
  auto add = [&key](uint64_t x, uint32_t bytes) {
    for (uint32_t b = 0; b < bytes; ++b) key = (key ^ ((x >> (8 * b)) & 0xFF)) * 0x100000001B3u;
  };
  add(gpu.vsh_program_hash(), 8);
  add(v.entry, 4);
  add(v.outputs, 4);
  for (uint32_t k = 0; k < pica::kShaderOutputs; ++k) add(v.out_reg[k], 1);
  for (uint32_t c = 0; c < 4; ++c) add(v.position[c], 1);
  for (uint32_t k = 0; k < 4; ++k)
    for (uint32_t c = 0; c < 4; ++c) add(v.ints[k][c], 1);
  add(instances, 4);  // 0 for the program itself
  for (uint32_t i = 0; i < n_; ++i) {
    if (entries_[i].key != key) continue;
    *shader = entries_[i].shader;
    *inputs = entries_[i].inputs;
    return pica::kNumRegs;
  }
  // A miss's translation, compile and link count as the shader stage (profile.h).
  profile::Scope build(profile::kShader);
  char* source;
  const uint32_t stop = pica::vsh_glsl(gpu, v, &source, inputs);
  if (stop != pica::kNumRegs) return stop;
  if (instances != 0) {  // the instanced variant
    char* variant = instanced_source(source, instances);
    free(source);
    if (variant == nullptr) return 0x111;  // not the translation's form: ours
    source = variant;
  }
  uint64_t hash = 0xCBF29CE484222325u;
  for (const char* p = source; *p != '\0'; ++p) hash = (hash ^ uint8_t(*p)) * 0x100000001B3u;
  if (n_ == cap_) {
    cap_ = cap_ ? 2 * cap_ : 8;
    entries_ = static_cast<Entry*>(realloc(entries_, cap_ * sizeof *entries_));
    if (entries_ == nullptr) abort();
  }
  // The key includes unused descriptors and loop bounds. In binary mode, share
  // the GL name for identical translations so linked pairs are loaded only once.
  // Compare the actual source on a hash hit, only on a configuration miss.
  if (lazy_) {
    for (uint32_t i = 0; i < n_; ++i) {
      const Entry& e = entries_[i];
      if (e.alias || e.source_hash != hash || e.instances != instances) continue;
      GLint length = 0;
      glGetShaderiv(e.shader, GL_SHADER_SOURCE_LENGTH, &length);
      if (length <= 0 || size_t(length) != strlen(source) + 1) continue;
      char* previous = static_cast<char*>(malloc(size_t(length)));
      if (!previous) abort();
      GLsizei written = 0;
      glGetShaderSource(e.shader, length, &written, previous);
      const bool same = written == length - 1 && strcmp(previous, source) == 0;
      free(previous);
      if (!same) continue;
      free(source);
      *shader = e.shader;
      // The first entry for this GL name owns compilation and deletion.
      entries_[n_++] = {key, e.shader, *inputs, hash, false, true, instances};
      return pica::kNumRegs;
    }
  }
  const GLuint s = glCreateShader(GL_VERTEX_SHADER);
  glShaderSource(s, 1, &source, nullptr);
  free(source);
  entries_[n_] = {key, s, *inputs, hash, false, false, instances};
  if (!lazy_ && !ensure_compiled(s)) {
    glDeleteShader(s);
    return 0x111;
  }
  ++n_;
  *shader = s;
  return pica::kNumRegs;
}

bool Cache::ensure_compiled(uint32_t shader) {
  // The entry may be the one get() is adding (entries_[n_]), not yet counted.
  for (uint32_t i = 0; i <= n_ && i < cap_; ++i) {
    Entry& e = entries_[i];
    if (e.shader != shader) continue;
    if (e.compiled) return true;
    glCompileShader(shader);  // in the caller's kShader scope (get(), fshader::Cache::get())
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
      char log[1024] = "";
      glGetShaderInfoLog(shader, sizeof log, nullptr, log);
      fprintf(stderr, "pica-replay: the vertex shader translation does not compile: %s\n", log);
      return false;
    }
    e.compiled = true;
    return true;
  }
  return false;
}

uint64_t Cache::source_hash(uint32_t shader) const {
  for (uint32_t i = 0; i < n_; ++i)
    if (entries_[i].shader == shader) return entries_[i].source_hash;
  return 0;
}

uint32_t Cache::instances(uint32_t shader) const {
  for (uint32_t i = 0; i < n_; ++i)
    if (entries_[i].shader == shader) return entries_[i].instances;
  return 0;
}

void set_uniforms(uint32_t program, const pica::VshConfig& v, const pica::Draw& d) {
  glUniform4fv(glGetUniformLocation(program, "c"), pica::kFloatUniforms, &v.c[0][0]);
  glUniform1i(glGetUniformLocation(program, "pica_b"), GLint(v.bools));
  glUniform2f(glGetUniformLocation(program, "pica_depth"), d.depth_scale, d.depth_offset);
}

}  // namespace vshader
