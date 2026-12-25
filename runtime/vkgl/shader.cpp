// GLSL ES to SPIR-V (shader.h). The text is read once: its top-level declarations are rewritten
// to what Vulkan's GLSL wants, and the reflection comes from the same reading, so that the offsets
// and bindings it returns are the ones the SPIR-V has (tests/vkgl/t_shader.cpp compares them).
// glslang then compiles the new text. The other functions work on the SPIR-V words.
#include "shader.h"

#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mutex>

#include "SPIRV/GlslangToSpv.h"
#include "glslang/Include/ResourceLimits.h"
#include "glslang/Public/ShaderLang.h"

namespace vkgl {
namespace {

// ---------------------------------------------------------------- the text

struct Token {
  size_t begin, end;
};

bool is_word(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

struct Source {
  std::string text;  // the source with comments blanked (newlines kept, for the log's lines)
  std::vector<Token> tokens;

  std::string word(size_t i) const {
    return i < tokens.size() ? text.substr(tokens[i].begin, tokens[i].end - tokens[i].begin)
                             : std::string();
  }
  bool is(size_t i, const char* s) const {
    return i < tokens.size() && text.compare(tokens[i].begin, tokens[i].end - tokens[i].begin, s) == 0;
  }
};

struct Edit {
  size_t begin, end;  // the replaced part of Source::text
  std::string with;
};

struct Rewrite {
  Stage stage;
  Source src;
  std::vector<Edit> edits;
  std::string* log;
  Module* out;

  bool stop(const std::string& what) {
    *log = "vkgl: STOP shader " + what;
    return false;
  }
  void replace(size_t first, size_t last, std::string with) {  // tokens first..last
    edits.push_back({src.tokens[first].begin, src.tokens[last].end, std::move(with)});
  }
};

// Blanks the comments, checks the preprocessor's directives and rewrites #version, and splits the
// rest into words and single characters.
bool tokenize(Rewrite& r, const char* source) {
  std::string& t = r.src.text;
  t = source;
  for (size_t i = 0; i < t.size(); ++i) {
    if (t[i] != '/' || i + 1 >= t.size()) continue;
    if (t[i + 1] == '/') {
      for (; i < t.size() && t[i] != '\n'; ++i) t[i] = ' ';
    } else if (t[i + 1] == '*') {
      const size_t end = t.find("*/", i + 2);
      const size_t stop = end == std::string::npos ? t.size() : end + 2;
      for (; i < stop; ++i)
        if (t[i] != '\n') t[i] = ' ';
      --i;
    }
  }
  bool version = false, line_start = true;
  for (size_t i = 0; i < t.size();) {
    const char c = t[i];
    if (c == '\n') line_start = true, ++i;
    else if (c == ' ' || c == '\t' || c == '\r') ++i;
    else if (c == '#' && line_start) {
      size_t end = t.find('\n', i);
      if (end == std::string::npos) end = t.size();
      size_t a = i + 1;
      while (a < end && (t[a] == ' ' || t[a] == '\t')) ++a;
      size_t b = a;
      while (b < end && is_word(t[b])) ++b;
      const std::string name = t.substr(a, b - a);
      if (name == "version") {
        const int v = atoi(t.c_str() + b);
        if (v != 300 && v != 310 && v != 320) return r.stop("#version " + std::to_string(v));
        r.edits.push_back({i, end, v == 320 ? "#version 320 es" : "#version 310 es"});
        version = true;
      } else if (name != "extension" && name != "pragma") {
        return r.stop("preprocessor directive #" + name);
      }
      i = end;
    } else {
      line_start = false;
      size_t end = i + 1;
      if (is_word(c))
        while (end < t.size() && is_word(t[end])) ++end;
      r.src.tokens.push_back({i, end});
      i = end;
    }
  }
  return version || r.stop("source without #version");
}

struct Type {
  const char* name;
  uint32_t gl, components;
};
const Type kTypes[] = {
    {"float", GL_FLOAT, 1},
    {"vec2", GL_FLOAT_VEC2, 2},
    {"vec3", GL_FLOAT_VEC3, 3},
    {"vec4", GL_FLOAT_VEC4, 4},
    {"int", GL_INT, 1},
    {"ivec2", GL_INT_VEC2, 2},
    {"ivec3", GL_INT_VEC3, 3},
    {"ivec4", GL_INT_VEC4, 4},
    {"uint", GL_UNSIGNED_INT, 1},
    {"uvec2", GL_UNSIGNED_INT_VEC2, 2},
    {"uvec3", GL_UNSIGNED_INT_VEC3, 3},
    {"uvec4", GL_UNSIGNED_INT_VEC4, 4},
    {"bool", GL_BOOL, 1},
    {"bvec2", GL_BOOL_VEC2, 2},
    {"bvec3", GL_BOOL_VEC3, 3},
    {"bvec4", GL_BOOL_VEC4, 4},
};
const Type* find_type(const std::string& name) {
  for (const Type& t : kTypes)
    if (name == t.name) return &t;
  return nullptr;
}
const Type* find_gl_type(uint32_t gl) {
  for (const Type& t : kTypes)
    if (gl == t.gl) return &t;
  return nullptr;
}
uint32_t sampler_type(const std::string& name) {
  if (name == "sampler2D") return GL_SAMPLER_2D;
  if (name == "usampler2D") return GL_UNSIGNED_INT_SAMPLER_2D;
  if (name == "isampler2D") return GL_INT_SAMPLER_2D;
  return 0;
}

// std140 (OpenGL ES 3.1, 7.6.2.2) for the types above: a scalar is 4 bytes, vec2 is aligned to 8,
// vec3 and vec4 to 16; an array's elements are 16 bytes apart. Places one member at *at.
void std140(uint32_t components, bool array, uint32_t count, uint32_t* at, uint32_t* offset,
            uint32_t* stride) {
  const uint32_t align = array || components > 2 ? 16 : 4 * components;
  *offset = (*at + align - 1) / align * align;
  *stride = array ? 16 : 4 * components;
  *at = *offset + (array ? 16 * count : 4 * components);
}
uint32_t round16(uint32_t x) { return (x + 15) / 16 * 16; }

struct Declarator {
  std::string name;
  bool array = false;
  uint32_t count = 1;
};

// `name [n], name, ..;` from token i. Leaves i at the ';'.
bool declarators(Rewrite& r, size_t* i, std::vector<Declarator>* list) {
  Source& s = r.src;
  for (;;) {
    Declarator d;
    d.name = s.word(*i);
    if (d.name.empty() || !is_word(d.name[0])) return r.stop("declaration near '" + d.name + "'");
    ++*i;
    if (s.is(*i, "[")) {
      const std::string n = s.word(*i + 1);
      char* end = nullptr;
      const unsigned long v = strtoul(n.c_str(), &end, 10);
      if (v == 0 || v > 65536 || !s.is(*i + 2, "]") || (*end != '\0' && strcmp(end, "u") != 0))
        return r.stop("array size of " + d.name);
      d.array = true, d.count = uint32_t(v);
      *i += 3;
    }
    list->push_back(std::move(d));
    if (s.is(*i, ",")) {
      ++*i;
      continue;
    }
    if (!s.is(*i, ";")) return r.stop("initialiser or declaration of " + list->back().name);
    return true;
  }
}

struct Layout {
  bool present = false, std140 = false;
  int location = -1, binding = -1;
  std::string other;  // the first qualifier that is none of the above
};

bool is_qualifier(const std::string& w) {
  return w == "highp" || w == "mediump" || w == "lowp" || w == "flat" || w == "smooth" ||
         w == "centroid" || w == "invariant" || w == "precise" || w == "const" || w == "uniform" ||
         w == "in" || w == "out" || w == "buffer" || w == "shared";
}

// What collects over the statements of one stage.
struct State {
  std::string members;       // the loose uniforms' block
  size_t block_edit = 0;     // the edit that becomes the block: the first loose uniform's
  uint32_t uniform_at = 0;
  uint32_t next_location = 0;  // of the next in/out without one
  uint32_t next_output = 0;
};

bool take_block(Rewrite& r, size_t first, size_t i, size_t last, const Layout& layout) {
  Source& s = r.src;
  const std::string name = s.word(i);
  if (r.stage != Stage::kVertex) return r.stop("uniform block " + name + " of a fragment stage");
  if (!r.out->blocks.empty()) return r.stop("second uniform block " + name);
  if (!layout.std140 || !layout.other.empty() || layout.location >= 0)
    return r.stop("layout of uniform block " + name);
  i += 2;  // the name and '{'
  uint32_t at = 0;
  while (!s.is(i, "}")) {
    while (is_qualifier(s.word(i))) ++i;
    const Type* type = find_type(s.word(i));
    if (type == nullptr) return r.stop("member type " + s.word(i) + " in block " + name);
    ++i;
    std::vector<Declarator> list;
    if (!declarators(r, &i, &list)) return false;
    ++i;  // ';'
    for (const Declarator& d : list) {
      uint32_t offset, stride;
      std140(type->components, d.array, d.count, &at, &offset, &stride);
    }
  }
  r.out->blocks.push_back({name, layout.binding < 0 ? 0u : uint32_t(layout.binding), round16(at)});
  // The layout is rewritten; the members stay.
  size_t u = first;
  while (u < last && !s.is(u, "uniform")) ++u;
  r.replace(first, u, "layout(std140, set = 0, binding = 2) uniform");
  return true;
}

// The top-level statement of the tokens first..last.
bool statement(Rewrite& r, State& st, size_t first, size_t last) {
  Source& s = r.src;
  size_t i = first;
  Layout layout;
  if (s.is(i, "layout")) {
    layout.present = true;
    for (i += 2; i < last && !s.is(i, ")"); ++i) {
      const std::string w = s.word(i);
      if (w == ",") continue;
      int* value = w == "location" ? &layout.location : w == "binding" ? &layout.binding : nullptr;
      if (value != nullptr && s.is(i + 1, "=")) {
        *value = atoi(s.word(i + 2).c_str());
        i += 2;
      } else if (w == "std140") {
        layout.std140 = true;
      } else if (layout.other.empty()) {
        layout.other = w;
      }
    }
    ++i;
  }
  const size_t qualifiers = i;
  std::string storage;
  for (; i < last && is_qualifier(s.word(i)); ++i) {
    const std::string w = s.word(i);
    if (w == "uniform" || w == "in" || w == "out" || w == "buffer" || w == "shared") storage = w;
  }
  if (storage.empty()) return true;  // a function, a global, a precision statement
  if (storage == "buffer" || storage == "shared") return r.stop(storage + " declaration");
  if (s.is(i + 1, "{")) {
    if (storage != "uniform") return r.stop("in/out block " + s.word(i));
    return take_block(r, first, i, last, layout);
  }

  const size_t type_at = i;
  const std::string type_name = s.word(i++);
  if (s.is(i, ";")) return true;  // `invariant`-like statements name no type
  std::string prefix;  // the qualifiers as written
  for (size_t q = qualifiers; q < type_at; ++q) prefix += s.word(q) + " ";
  std::vector<Declarator> list;
  if (!declarators(r, &i, &list)) return false;
  const std::string& name = list[0].name;

  if (storage == "uniform") {
    if (layout.present) return r.stop("layout of uniform " + name);
    const uint32_t sampler = sampler_type(type_name);
    if (sampler != 0) {
      if (r.stage != Stage::kFragment) return r.stop("sampler " + name + " of a vertex stage");
      std::string text;
      for (const Declarator& d : list) {
        if (d.array) return r.stop("sampler array " + d.name);
        const uint32_t binding = uint32_t(r.out->samplers.size());
        if (binding >= kMaxSamplers) return r.stop("more than 4 samplers: " + d.name);
        r.out->samplers.push_back({d.name, sampler, binding});
        text += "layout(set = 1, binding = " + std::to_string(binding) + ") " + prefix +
                type_name + " " + d.name + "; ";
      }
      r.replace(first, last, std::move(text));
      return true;
    }
    const Type* type = find_type(type_name);
    if (type == nullptr) return r.stop("uniform type " + type_name + " of " + name);
    for (const Declarator& d : list) {
      uint32_t offset, stride;
      std140(type->components, d.array, d.count, &st.uniform_at, &offset, &stride);
      r.out->uniforms.push_back({d.name, type->gl, d.count, offset, stride, d.array});
      for (size_t q = qualifiers; q < type_at; ++q)
        if (!s.is(q, "uniform")) st.members += s.word(q) + " ";
      st.members += type_name + " " + d.name;
      if (d.array) st.members += "[" + std::to_string(d.count) + "]";
      st.members += "; ";
    }
    if (r.out->uniforms.size() == list.size()) st.block_edit = r.edits.size();
    r.replace(first, last, "");
    return true;
  }

  // in or out
  const Type* type = find_type(type_name);
  if (type == nullptr || type->gl == GL_BOOL || type->gl == GL_BOOL_VEC2 ||
      type->gl == GL_BOOL_VEC3 || type->gl == GL_BOOL_VEC4)
    return r.stop(storage + " type " + type_name + " of " + name);
  if (!layout.other.empty() || layout.binding >= 0 || layout.std140)
    return r.stop("layout of " + name);
  const bool input = storage == "in";
  // The vertex stage's inputs may name their attribute, the fragment stage's outputs their colour;
  // a varying gets its place here (join() sets the fragment stage's to the vertex stage's).
  const bool may_name = (r.stage == Stage::kVertex) == input;
  if (layout.location >= 0 && !may_name) return r.stop("location of varying " + name);
  std::vector<Variable>& vars = input ? r.out->inputs : r.out->outputs;
  std::string text;
  uint32_t location = layout.location >= 0 ? uint32_t(layout.location) : 0;
  for (const Declarator& d : list) {
    if (d.array) return r.stop(storage + " array " + d.name);
    if (layout.location < 0) {
      // Past the places the earlier declarations took, explicit ones included.
      location = input ? st.next_location : st.next_output;
      for (bool taken = true; taken;) {
        taken = false;
        for (const Variable& v : vars)
          if (v.location == location) ++location, taken = true;
      }
      (input ? st.next_location : st.next_output) = location + 1;
    }
    for (const Variable& v : vars)
      if (v.location == location) return r.stop("two " + storage + " at one location: " + d.name);
    vars.push_back({d.name, type->gl, location});
    text += "layout(location = " + std::to_string(location) + ") " + prefix + type_name + " " +
            d.name + "; ";
    ++location;
  }
  r.replace(first, last, std::move(text));
  return true;
}

// The whole text for glslang, and the reflection in r.out.
bool rewrite(Rewrite& r, const char* source, std::string* text) {
  if (!tokenize(r, source)) return false;
  Source& s = r.src;
  State st;
  const size_t n = s.tokens.size();
  for (size_t first = 0; first < n;) {
    size_t i = first;
    int parens = 0;
    bool done = false;
    for (; i < n && !done; ++i) {
      if (s.is(i, "(")) ++parens;
      else if (s.is(i, ")")) --parens;
      else if (s.is(i, ";") && parens == 0) done = true;
      else if (s.is(i, "{") && parens == 0) {
        const bool function = i > first && s.is(i - 1, ")");
        int depth = 1;
        for (++i; i < n && depth > 0; ++i) depth += s.is(i, "{") ? 1 : s.is(i, "}") ? -1 : 0;
        --i;
        done = function;
      }
    }
    if (!done) break;  // glslang names what is wrong with an unfinished statement
    if (!statement(r, st, first, i - 1)) return false;
    first = i;
  }
  if (!r.out->uniforms.empty()) {
    const bool vertex = r.stage == Stage::kVertex;
    r.edits[st.block_edit].with = std::string("layout(std140, set = 0, binding = ") +
                                  (vertex ? "0) uniform vkgl_vertex { " : "1) uniform vkgl_fragment { ") +
                                  st.members + "};";
    r.out->uniform_bytes = round16(st.uniform_at);
  }
  for (size_t i = 0; i < n; ++i) {
    const std::string w = s.word(i);
    if (w == "gl_VertexID") r.replace(i, i, "gl_VertexIndex");
    else if (w == "gl_InstanceID") r.replace(i, i, "gl_InstanceIndex");
    else if (w == "main" && r.stage == Stage::kVertex && s.is(i + 1, "("))
      r.replace(i, i, "vkgl_main");
  }
  // Edits do not overlap, except a renamed word inside a statement already rewritten: rewritten
  // statements are declarations and hold none of those words.
  std::vector<const Edit*> order;
  order.reserve(r.edits.size());
  for (const Edit& e : r.edits) order.push_back(&e);
  for (size_t i = 1; i < order.size(); ++i)
    for (size_t k = i; k > 0 && order[k]->begin < order[k - 1]->begin; --k)
      std::swap(order[k], order[k - 1]);
  size_t at = 0;
  for (const Edit* e : order) {
    if (e->begin < at) return r.stop("a declaration inside another");
    text->append(s.text, at, e->begin - at);
    text->append(e->with);
    at = e->end;
  }
  text->append(s.text, at, std::string::npos);
  if (r.stage == Stage::kVertex) {
    // GL clips z to -w..w, Vulkan to 0..w. A point needs a size in Vulkan 1.1; writing one for
    // other primitives has no effect. capture() turns the constant off.
    *text +=
        "\nlayout(constant_id = 0) const bool vkgl_depth_remap = true;\n"
        "void main() {\n"
        "  gl_PointSize = 1.0;\n"
        "  vkgl_main();\n"
        "  if (vkgl_depth_remap) gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n"
        "}\n";
  }
  return true;
}

// ---------------------------------------------------------------- glslang

// The limits glslang checks a source against: what OpenGL ES 3.2 guarantees or more.
TBuiltInResource resources() {
  TBuiltInResource r = {};
  r.maxVertexAttribs = 16;
  r.maxVertexUniformVectors = 1024;
  r.maxVertexUniformComponents = 4096;
  r.maxFragmentUniformVectors = 1024;
  r.maxFragmentUniformComponents = 4096;
  r.maxVaryingVectors = 32;
  r.maxVaryingFloats = 128;
  r.maxVaryingComponents = 128;
  r.maxVertexOutputVectors = 32;
  r.maxVertexOutputComponents = 128;
  r.maxFragmentInputVectors = 32;
  r.maxFragmentInputComponents = 128;
  r.maxDrawBuffers = 8;
  r.maxVertexTextureImageUnits = 16;
  r.maxTextureImageUnits = 16;
  r.maxCombinedTextureImageUnits = 80;
  r.minProgramTexelOffset = -8;
  r.maxProgramTexelOffset = 7;
  r.maxSamples = 4;
  r.maxDualSourceDrawBuffersEXT = 1;  // glslang's built-ins declare an array of this size
  r.maxTransformFeedbackBuffers = 4;
  r.maxTransformFeedbackInterleavedComponents = 64;
  r.limits.nonInductiveForLoops = true;
  r.limits.whileLoops = true;
  r.limits.doWhileLoops = true;
  r.limits.generalUniformIndexing = true;
  r.limits.generalAttributeMatrixVectorIndexing = true;
  r.limits.generalVaryingIndexing = true;
  r.limits.generalSamplerIndexing = true;
  r.limits.generalVariableIndexing = true;
  r.limits.generalConstantMatrixVectorIndexing = true;
  return r;
}

bool to_spirv(Stage stage, const std::string& text, std::vector<uint32_t>* spirv,
              std::string* log) {
  static std::once_flag once;
  std::call_once(once, [] { glslang::InitializeProcess(); });
  static const TBuiltInResource limits = resources();
  const EShLanguage lang = stage == Stage::kVertex ? EShLangVertex : EShLangFragment;
  glslang::TShader shader(lang);
  const char* p = text.c_str();
  shader.setStrings(&p, 1);
  shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
  shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
  shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
  const EShMessages messages = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
  if (!shader.parse(&limits, 310, false, messages)) {
    *log = shader.getInfoLog();
    return false;
  }
  glslang::TProgram program;
  program.addShader(&shader);
  if (!program.link(messages)) {
    *log = program.getInfoLog();
    return false;
  }
  glslang::SpvOptions options;
  options.disableOptimizer = true;
  glslang::GlslangToSpv(*program.getIntermediate(lang), *spirv, &options);
  return !spirv->empty();
}

// ---------------------------------------------------------------- SPIR-V words

// The instructions and values this file reads (SPIR-V specification, "Binary Form").
constexpr uint32_t kMagic = 0x07230203;
constexpr size_t kHeader = 5;
enum : uint32_t {
  kOpName = 5,
  kOpEntryPoint = 15,
  kOpExecutionMode = 16,
  kOpCapability = 17,
  kOpTypePointer = 32,
  kOpSpecConstantTrue = 48,
  kOpSpecConstantFalse = 49,
  kOpVariable = 59,
  kOpDecorate = 71,
  kOpMemberDecorate = 72,
  kOpKill = 252,
  kOpTerminateInvocation = 4416,
  kDecorationSpecId = 1,
  kDecorationBuiltIn = 11,
  kDecorationLocation = 30,
  kDecorationOffset = 35,
  kDecorationXfbBuffer = 36,
  kDecorationXfbStride = 37,
  kModeXfb = 11,
  kModeDepthReplacing = 12,
  kCapabilityTransformFeedback = 53,
  kStorageInput = 1,
  kStorageOutput = 3,
};

// Calls f(at, op, words) for every instruction; false when the words do not make whole ones.
template <class F>
bool walk(const std::vector<uint32_t>& w, F f) {
  if (w.size() < kHeader || w[0] != kMagic) return false;
  for (size_t at = kHeader; at < w.size();) {
    const uint32_t n = w[at] >> 16;
    if (n == 0 || n > w.size() - at) return false;
    f(at, w[at] & 0xFFFF, n);
    at += n;
  }
  return true;
}

// The id of the variable named `name` in storage class `storage`, 0 when there is none.
uint32_t variable(const std::vector<uint32_t>& w, const std::string& name, uint32_t storage) {
  std::vector<uint32_t> named;
  uint32_t found = 0;
  walk(w, [&](size_t at, uint32_t op, uint32_t n) {
    if (op == kOpName && n >= 3) {
      const char* s = reinterpret_cast<const char*>(&w[at + 2]);
      if (strnlen(s, (n - 2) * 4) == name.size() && memcmp(s, name.data(), name.size()) == 0)
        named.push_back(w[at + 1]);
    } else if (op == kOpVariable && n >= 4 && w[at + 3] == storage) {
      for (uint32_t id : named)
        if (id == w[at + 2]) found = id;
    }
  });
  return found;
}

}  // namespace

bool compile(Stage stage, const char* source, Module* out, std::string* log) {
  log->clear();
  *out = Module();
  out->stage = stage;
  out->source = source;
  Rewrite r{stage, {}, {}, log, out};
  std::string text;
  if (!rewrite(r, source, &text)) return false;
  if (!to_spirv(stage, text, &out->spirv, log)) return false;
  const std::vector<uint32_t>& w = out->spirv;
  walk(w, [&](size_t at, uint32_t op, uint32_t n) {
    if (op == kOpKill || op == kOpTerminateInvocation) out->discards = true;
    if (op == kOpExecutionMode && n >= 3 && w[at + 2] == kModeDepthReplacing)
      out->writes_depth = true;
  });
  return true;
}

bool join(const Module& vertex, const Module& fragment, std::vector<uint32_t>* fragment_spirv,
          std::string* log) {
  log->clear();
  *fragment_spirv = fragment.spirv;
  std::vector<uint32_t>& w = *fragment_spirv;
  for (const Variable& in : fragment.inputs) {
    const Variable* out = nullptr;
    for (const Variable& v : vertex.outputs)
      if (v.name == in.name) out = &v;
    if (out == nullptr) {
      *log = "vkgl: the fragment stage's varying " + in.name + " is no output of the vertex stage";
      return false;
    }
    if (out->type != in.type) {
      *log = "vkgl: the varying " + in.name + " has two types";
      return false;
    }
    const uint32_t id = variable(w, in.name, kStorageInput);
    if (id == 0) continue;  // not in the SPIR-V: nothing reads it
    walk(w, [&](size_t at, uint32_t op, uint32_t n) {
      if (op == kOpDecorate && n >= 4 && w[at + 1] == id && w[at + 2] == kDecorationLocation)
        w[at + 3] = out->location;
    });
  }
  return true;
}

bool capture(const Module& vertex, const char* const* names, uint32_t count,
             std::vector<uint32_t>* spirv, std::string* log) {
  log->clear();
  const std::vector<uint32_t>& w = vertex.spirv;
  uint32_t entry = 0, position_struct = 0, position_member = 0, position_var = 0, remap = 0;
  size_t annotations = 0, modes = 0;
  std::vector<uint32_t> pointers;  // of the position's struct
  const bool whole = walk(w, [&](size_t at, uint32_t op, uint32_t n) {
    if (op == kOpEntryPoint && n >= 3) entry = w[at + 2], modes = at + n;
    if (op == kOpExecutionMode) modes = at + n;
    if ((op == kOpDecorate || op == kOpMemberDecorate) && annotations == 0) annotations = at;
    if (op == kOpMemberDecorate && n >= 5 && w[at + 3] == kDecorationBuiltIn && w[at + 4] == 0)
      position_struct = w[at + 1], position_member = w[at + 2];
    if (op == kOpDecorate && n >= 4 && w[at + 2] == kDecorationSpecId && w[at + 3] == 0)
      remap = w[at + 1];
    if (op == kOpTypePointer && n >= 4 && w[at + 3] == position_struct) pointers.push_back(w[at + 1]);
    if (op == kOpVariable && n >= 4 && w[at + 3] == kStorageOutput)
      for (uint32_t p : pointers)
        if (p == w[at + 1]) position_var = w[at + 2];
  });
  if (vertex.stage != Stage::kVertex || !whole || entry == 0 || annotations == 0) {
    *log = "vkgl: capture: not a vertex stage";
    return false;
  }
  struct Captured {
    uint32_t id, offset;
    bool position;
  };
  std::vector<Captured> list;
  uint32_t stride = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const std::string name = names[i];
    for (uint32_t k = 0; k < i; ++k)
      if (name == names[k]) {
        *log = "vkgl: capture: " + name + " twice";
        return false;
      }
    if (name == "gl_Position") {
      if (position_var == 0) {
        *log = "vkgl: capture: no gl_Position";
        return false;
      }
      list.push_back({position_var, stride, true});
      stride += 16;
      continue;
    }
    const Variable* v = nullptr;
    for (const Variable& o : vertex.outputs)
      if (o.name == name) v = &o;
    const uint32_t id = v != nullptr ? variable(w, name, kStorageOutput) : 0;
    const Type* type = v != nullptr ? find_gl_type(v->type) : nullptr;
    if (id == 0 || type == nullptr) {
      *log = "vkgl: capture: " + name + " is no output of the vertex stage";
      return false;
    }
    list.push_back({id, stride, false});
    stride += 4 * type->components;
  }
  if (list.empty()) {
    *log = "vkgl: capture: nothing to capture";
    return false;
  }
  std::vector<uint32_t> decorations;
  for (const Captured& c : list) {
    if (c.position) {
      const uint32_t o[] = {5u << 16 | kOpMemberDecorate, position_struct, position_member,
                            kDecorationOffset, c.offset};
      decorations.insert(decorations.end(), o, o + 5);
    } else {
      const uint32_t o[] = {4u << 16 | kOpDecorate, c.id, kDecorationOffset, c.offset};
      decorations.insert(decorations.end(), o, o + 4);
    }
    const uint32_t d[] = {4u << 16 | kOpDecorate, c.id, kDecorationXfbBuffer, 0,
                          4u << 16 | kOpDecorate, c.id, kDecorationXfbStride, stride};
    decorations.insert(decorations.end(), d, d + 8);
  }
  std::vector<uint32_t> out(w.begin(), w.begin() + kHeader);
  out.push_back(2u << 16 | kOpCapability);
  out.push_back(kCapabilityTransformFeedback);
  walk(w, [&](size_t at, uint32_t op, uint32_t n) {
    if (at == modes) {
      out.push_back(3u << 16 | kOpExecutionMode);
      out.push_back(entry);
      out.push_back(kModeXfb);
    }
    if (at == annotations) out.insert(out.end(), decorations.begin(), decorations.end());
    const size_t start = out.size();
    out.insert(out.end(), w.begin() + long(at), w.begin() + long(at + n));
    if (op == kOpSpecConstantTrue && n >= 3 && w[at + 2] == remap)
      out[start] = n << 16 | kOpSpecConstantFalse;
  });
  *spirv = std::move(out);
  return true;
}

// ---------------------------------------------------------------- bytes

namespace {

// Magic, version, the payload's size and its FNV-1a. A change of what write() puts after them
// takes a new version.
constexpr uint32_t kBytesMagic = 0x53474B56;  // "VKGS"
constexpr uint32_t kBytesVersion = 2;
constexpr size_t kBytesHeader = 4 + 4 + 4 + 8;

uint64_t fnv(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325u;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3u;
  return h;
}

struct Writer {
  std::vector<uint8_t>& b;
  void u32(uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
  }
  void str(const std::string& s) {
    u32(uint32_t(s.size()));
    b.insert(b.end(), s.begin(), s.end());
  }
  void vars(const std::vector<Variable>& v) {
    u32(uint32_t(v.size()));
    for (const Variable& x : v) str(x.name), u32(x.type), u32(x.location);
  }
};

struct Reader {
  const uint8_t* p;
  size_t left;
  bool ok = true;
  uint32_t u32() {
    if (left < 4) {
      ok = false, left = 0;
      return 0;
    }
    const uint32_t v = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
                       uint32_t(p[3]) << 24;
    p += 4, left -= 4;
    return v;
  }
  std::string str() {
    const uint32_t n = u32();
    if (n > left) {
      ok = false, left = 0;
      return {};
    }
    std::string s(reinterpret_cast<const char*>(p), n);
    p += n, left -= n;
    return s;
  }
  // A count of records of at least `bytes` each: never more than what is left holds.
  uint32_t count(uint32_t bytes) {
    const uint32_t n = u32();
    if (n > left / bytes) {
      ok = false, left = 0;
      return 0;
    }
    return n;
  }
  void vars(std::vector<Variable>* v) {
    for (uint32_t i = 0, n = count(12); i < n; ++i) {
      Variable x;
      x.name = str(), x.type = u32(), x.location = u32();
      v->push_back(std::move(x));
    }
  }
};

}  // namespace

void write(const Module& m, std::vector<uint8_t>* out) {
  std::vector<uint8_t> body;
  Writer w{body};
  w.u32(uint32_t(m.stage));
  w.u32((m.writes_depth ? 1u : 0u) | (m.discards ? 2u : 0u));
  w.u32(uint32_t(m.spirv.size()));
  for (uint32_t x : m.spirv) w.u32(x);
  w.u32(m.uniform_bytes);
  w.u32(uint32_t(m.uniforms.size()));
  for (const Uniform& u : m.uniforms) {
    w.str(u.name), w.u32(u.type), w.u32(u.count), w.u32(u.offset), w.u32(u.stride);
    w.u32(u.array ? 1 : 0);
  }
  w.u32(uint32_t(m.samplers.size()));
  for (const Sampler& s : m.samplers) w.str(s.name), w.u32(s.type), w.u32(s.binding);
  w.u32(uint32_t(m.blocks.size()));
  for (const Block& b : m.blocks) w.str(b.name), w.u32(b.binding), w.u32(b.size);
  w.vars(m.inputs);
  w.vars(m.outputs);
  w.str(m.source);
  const uint64_t hash = fnv(body.data(), body.size());
  Writer head{*out};
  head.u32(kBytesMagic);
  head.u32(kBytesVersion);
  head.u32(uint32_t(body.size()));
  head.u32(uint32_t(hash)), head.u32(uint32_t(hash >> 32));
  out->insert(out->end(), body.begin(), body.end());
}

bool read(const uint8_t* bytes, size_t size, Module* out, size_t* used) {
  Reader head{bytes, size};
  if (head.u32() != kBytesMagic || head.u32() != kBytesVersion) return false;
  const uint32_t n = head.u32();
  uint64_t hash = head.u32();
  hash |= uint64_t(head.u32()) << 32;
  if (!head.ok || n > head.left || fnv(head.p, n) != hash) return false;
  Reader r{head.p, n};
  Module m;
  const uint32_t stage = r.u32(), flags = r.u32();
  if (stage > 1 || flags > 3) return false;
  m.stage = Stage(stage);
  m.writes_depth = (flags & 1) != 0, m.discards = (flags & 2) != 0;
  const uint32_t words = r.count(4);
  m.spirv.reserve(words);
  for (uint32_t i = 0; i < words; ++i) m.spirv.push_back(r.u32());
  if (!walk(m.spirv, [](size_t, uint32_t, uint32_t) {})) return false;
  m.uniform_bytes = r.u32();
  for (uint32_t i = 0, k = r.count(24); i < k; ++i) {
    Uniform u;
    u.name = r.str(), u.type = r.u32(), u.count = r.u32(), u.offset = r.u32(), u.stride = r.u32();
    const uint32_t array = r.u32();
    u.array = array != 0;
    // Its last element lies inside the block.
    if (array > 1 || u.count == 0 || find_gl_type(u.type) == nullptr ||
        uint64_t(u.offset) + uint64_t(u.count - 1) * u.stride +
                4 * find_gl_type(u.type)->components > m.uniform_bytes)
      return false;
    m.uniforms.push_back(std::move(u));
  }
  for (uint32_t i = 0, k = r.count(12); i < k; ++i) {
    Sampler s;
    s.name = r.str(), s.type = r.u32(), s.binding = r.u32();
    if (s.binding >= kMaxSamplers) return false;
    m.samplers.push_back(std::move(s));
  }
  for (uint32_t i = 0, k = r.count(12); i < k; ++i) {
    Block b;
    b.name = r.str(), b.binding = r.u32(), b.size = r.u32();
    m.blocks.push_back(std::move(b));
  }
  r.vars(&m.inputs);
  r.vars(&m.outputs);
  m.source = r.str();
  if (!r.ok || r.left != 0 || m.blocks.size() > 1 || m.samplers.size() > kMaxSamplers) return false;
  *out = std::move(m);
  *used = kBytesHeader + n;
  return true;
}

}  // namespace vkgl
