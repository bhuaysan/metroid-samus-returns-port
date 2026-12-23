// runtime/vkgl/shader.h on every shape of shader the renderer and the app write: the string
// constants of their sources (read from the files, so that a new one is compiled too), the
// combiner, texture unit, fog, lighting and vertex translations, and the instanced variant. The
// reflection is compared with the decorations in the SPIR-V. Then join(), capture(), write() and
// read(), and what stops. Run from the repository's root; with a directory as the argument every
// module is written there for spirv-val (tests/vkgl/run.sh).
#include <GLES3/gl32.h>
#include <dirent.h>
#include <time.h>

#include <algorithm>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "blit.h"
#include "combiner.h"
#include "fog.h"
#include "shader.h"
#include "texunit.h"
#include "vsh_test.h"
#include "vshader.h"

namespace {

using vkgl::Module;
using vkgl::Stage;

const char* g_dir = nullptr;
uint32_t g_dumped = 0, g_compiled = 0;
double g_total_ms = 0, g_max_ms = 0;

void dump(const std::vector<uint32_t>& spirv) {
  if (g_dir == nullptr) return;
  char path[1024];
  snprintf(path, sizeof path, "%s/m%05u.spv", g_dir, g_dumped++);
  FILE* f = fopen(path, "wb");
  CHECK(f != nullptr);
  CHECK(fwrite(spirv.data(), 4, spirv.size(), f) == spirv.size());
  CHECK(fclose(f) == 0);
}

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

// ---- the decorations of a module, to compare the reflection with

struct Words {
  const std::vector<uint32_t>& w;
  template <class F>
  void each(uint32_t op, F f) const {
    for (size_t at = 5; at < w.size(); at += w[at] >> 16) {
      CHECK(w[at] >> 16 != 0);
      if ((w[at] & 0xFFFF) == op) f(&w[at], w[at] >> 16);
    }
  }
  uint32_t named(const std::string& name) const {
    uint32_t id = 0;
    each(5 /* OpName */, [&](const uint32_t* i, uint32_t) {
      if (name == reinterpret_cast<const char*>(i + 2)) id = i[1];
    });
    return id;
  }
  uint32_t decoration(uint32_t id, uint32_t which) const {
    uint32_t v = ~0u;
    each(71 /* OpDecorate */, [&](const uint32_t* i, uint32_t n) {
      if (i[1] == id && i[2] == which) v = n > 3 ? i[3] : 1;
    });
    return v;
  }
};
constexpr uint32_t kSpecId = 1, kBinding = 33, kSet = 34, kLocation = 30, kArrayStride = 6,
                   kOffset = 35;

void check_reflection(const Module& m) {
  const Words s{m.spirv};
  if (!m.uniforms.empty()) {
    const uint32_t block = s.named(m.stage == Stage::kVertex ? "vkgl_vertex" : "vkgl_fragment");
    CHECK(block != 0);
    std::vector<uint32_t> members;
    s.each(30 /* OpTypeStruct */, [&](const uint32_t* i, uint32_t n) {
      if (i[1] == block) members.assign(i + 2, i + n);
    });
    CHECK(members.size() == m.uniforms.size());
    for (size_t k = 0; k < members.size(); ++k) {
      const vkgl::Uniform& u = m.uniforms[k];
      std::string name;
      s.each(6 /* OpMemberName */, [&](const uint32_t* i, uint32_t) {
        if (i[1] == block && i[2] == k) name = reinterpret_cast<const char*>(i + 3);
      });
      CHECK(name == u.name);
      uint32_t offset = ~0u;
      s.each(72 /* OpMemberDecorate */, [&](const uint32_t* i, uint32_t) {
        if (i[1] == block && i[2] == k && i[3] == kOffset) offset = i[4];
      });
      CHECK(offset == u.offset);
      if (u.array) CHECK(s.decoration(members[k], kArrayStride) == u.stride);
    }
    // The block's variable: a pointer to the struct.
    uint32_t pointer = 0, var = 0;
    s.each(32 /* OpTypePointer */, [&](const uint32_t* i, uint32_t) {
      if (i[3] == block) pointer = i[1];
    });
    s.each(59 /* OpVariable */, [&](const uint32_t* i, uint32_t) {
      if (i[1] == pointer) var = i[2];
    });
    CHECK(s.decoration(var, kSet) == 0);
    CHECK(s.decoration(var, kBinding) == (m.stage == Stage::kVertex ? 0u : 1u));
    const vkgl::Uniform& last = m.uniforms.back();
    CHECK(m.uniform_bytes % 16 == 0 && m.uniform_bytes >= last.offset + 4);
  } else {
    CHECK(m.uniform_bytes == 0);
  }
  for (const vkgl::Sampler& x : m.samplers) {
    const uint32_t var = s.named(x.name);
    CHECK(var != 0 && s.decoration(var, kSet) == 1 && s.decoration(var, kBinding) == x.binding);
  }
  for (const vkgl::Block& b : m.blocks) {
    const uint32_t block = s.named(b.name);
    uint32_t pointer = 0, var = 0;
    s.each(32, [&](const uint32_t* i, uint32_t) {
      if (i[3] == block) pointer = i[1];
    });
    s.each(59, [&](const uint32_t* i, uint32_t) {
      if (i[1] == pointer) var = i[2];
    });
    CHECK(var != 0 && s.decoration(var, kSet) == 0 && s.decoration(var, kBinding) == 2);
  }
  for (const std::vector<vkgl::Variable>* list : {&m.inputs, &m.outputs})
    for (const vkgl::Variable& v : *list) {
      const uint32_t var = s.named(v.name);
      CHECK(var != 0 && s.decoration(var, kLocation) == v.location);
    }
}

Module must(Stage stage, const std::string& source) {
  Module m;
  std::string log;
  const double t0 = now_ms();
  const bool ok = vkgl::compile(stage, source.c_str(), &m, &log);
  const double ms = now_ms() - t0;
  g_total_ms += ms;
  g_max_ms = std::max(g_max_ms, ms);
  ++g_compiled;
  if (!ok) printf("%s\n%s\n", log.c_str(), source.c_str());
  CHECK(ok);
  CHECK(m.stage == stage && !m.spirv.empty() && m.spirv[0] == 0x07230203 && m.spirv[1] == 0x10300);
  check_reflection(m);
  dump(m.spirv);
  return m;
}

bool join(const Module& v, const Module& f, std::string* log = nullptr) {
  std::vector<uint32_t> spirv;
  std::string l;
  const bool ok = vkgl::join(v, f, &spirv, log != nullptr ? log : &l);
  if (!ok) return false;
  const Words s{spirv};
  for (const vkgl::Variable& in : f.inputs)
    for (const vkgl::Variable& out : v.outputs)
      if (in.name == out.name) CHECK(s.decoration(s.named(in.name), kLocation) == out.location);
  dump(spirv);
  return true;
}

// ---- the string constants of the sources

// The C++ string literals of `text` from *at on that follow one another, unescaped.
std::string literal(const std::string& text, size_t* at) {
  std::string s;
  size_t i = *at;
  for (;;) {
    size_t j = i;
    for (;;) {  // blanks and comments between the literals
      while (j < text.size() && strchr(" \t\r\n", text[j])) ++j;
      if (text.compare(j, 2, "//") == 0) j = text.find('\n', j);
      else break;
    }
    if (j >= text.size() || text[j] != '"') break;
    for (++j; j < text.size() && text[j] != '"'; ++j) {
      if (text[j] != '\\') s += text[j];
      else s += text[++j] == 'n' ? '\n' : text[j];
    }
    i = j + 1;
  }
  *at = i;
  return s;
}

std::string slurp(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  CHECK(f != nullptr);
  std::string s;
  char buf[65536];
  for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
  fclose(f);
  return s;
}

// Every literal of `path` that starts a shader. Those with "%" conversions are a printf's.
uint32_t sources_of(const std::string& path, std::vector<Module>* vertex,
                    std::vector<Module>* fragment) {
  const std::string text = slurp(path);
  uint32_t n = 0;
  for (size_t at = text.find("\"#version"); at != std::string::npos;
       at = text.find("\"#version", at)) {
    size_t i = at;
    const std::string source = literal(text, &i);
    at = i;
    if (source.find("void main") == std::string::npos) continue;
    if (source.find("%s") != std::string::npos || source.find("%u") != std::string::npos) continue;
    const bool vs = source.find("gl_Position") != std::string::npos;
    (vs ? vertex : fragment)->push_back(must(vs ? Stage::kVertex : Stage::kFragment, source));
    ++n;
  }
  return n;
}

void file_shaders() {
  std::vector<Module> v, f;
  CHECK(sources_of("runtime/pica/replay/targets.cpp", &v, &f) >= 6);
  const size_t targets_v = v.size(), targets_f = f.size();
  CHECK(targets_v >= 1 && targets_f >= 5);
  for (size_t i = 0; i < targets_f; ++i) CHECK(join(v[0], f[i]));
  CHECK(sources_of("app/jni/app.cpp", &v, &f) >= 1);
  const Module blit_v = must(Stage::kVertex, blit::kVertex);
  const Module blit_f = must(Stage::kFragment, blit::kFragment);
  CHECK(join(blit_v, blit_f));
  CHECK(join(blit_v, f.back()));  // the overlay's fragment stage with the blit's quad
  CHECK(blit_f.samplers.size() == 1 && blit_f.samplers[0].name == "image");
  CHECK(blit_f.uniforms.size() == 3 && blit_f.uniforms[0].name == "size" &&
        blit_f.uniforms[0].type == GL_INT_VEC2 && blit_f.uniforms[1].offset == 8 &&
        blit_f.uniforms[2].type == GL_INT && blit_f.uniforms[2].offset == 16 &&
        blit_f.uniform_bytes == 32);
  // The GL tests' own shaders, which run on Vulkan too.
  uint32_t n = 0;
  for (const char* dir : {"tests/pica", "tests/app"}) {
    DIR* d = opendir(dir);
    CHECK(d != nullptr);
    std::vector<std::string> names;
    for (dirent* e; (e = readdir(d)) != nullptr;) {
      const std::string name = e->d_name;
      // g_prelink also holds sources that must not compile.
      if (name != "g_prelink.cpp" && (name.ends_with(".cpp") || name.ends_with(".h")))
        names.push_back(std::string(dir) + "/" + name);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) n += sources_of(name, &v, &f);
  }
  CHECK(n >= 8);
}

// ---- the translations

// The output map of the combiner's cases: every vertex output is mapped.
pica::VshConfig full_map() {
  pica::VshConfig v = {};
  v.outputs = 7;
  for (uint32_t k = 0; k < 7; ++k) v.out_reg[k] = uint8_t(k);
  for (uint32_t k = 0; k < 4; ++k) v.position[k] = uint8_t(k), v.colour[k] = uint8_t(4 + k);
  for (uint32_t k = 0; k < 3; ++k)
    v.texcoord[k][0] = uint8_t(8 + 2 * k), v.texcoord[k][1] = uint8_t(9 + 2 * k);
  for (uint32_t k = 0; k < 4; ++k) v.normquat[k] = uint8_t(16 + k);
  for (uint32_t k = 0; k < 3; ++k) v.view[k] = uint8_t(20 + k);
  v.semantics = 0xFFFFFF;
  return v;
}

uint32_t g_seed = 0x070B0001;
uint32_t rnd(uint32_t n) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return (g_seed >> 8) % n;
}

void set(pica::Gpu& g, uint32_t id, uint32_t value) {
  const uint32_t w[] = {value, hdr(id, 0xF, 0, false)};
  g.submit(w, 2);
}

// Six random stages combiner_config() takes; false when it refuses them.
bool random_combiner(pica::Combiner* c) {
  static const uint32_t kSources[] = {0, 3, 4, 5, 13, 14, 15};
  static const uint32_t kOps[] = {0, 1, 2, 3, 4, 5, 8, 9, 12, 13};
  pica::Gpu g;
  set(g, 0x080, 0x407);
  set(g, 0x0E0, rnd(256) << 8);
  set(g, 0x0FD, rnd(0x7FFFFFFF));
  set(g, 0x1C6, 1);
  for (uint32_t i = 0; i < 6; ++i) {
    uint32_t src = 0, op = 0;
    for (uint32_t h = 0; h < 2; ++h)
      for (uint32_t k = 0; k < 3; ++k) {
        src |= kSources[rnd(7)] << (16 * h + 4 * k);
        op |= h == 0 ? kOps[rnd(10)] << (4 * k) : rnd(8) << (12 + 4 * k);
      }
    const uint32_t b = pica::texenv_reg(i);
    set(g, b, src);
    set(g, b + 1, op);
    set(g, b + 2, rnd(10) | rnd(10) << 16);
    set(g, b + 3, rnd(0x7FFFFFFF));
    set(g, b + 4, rnd(3) | rnd(3) << 16);
  }
  return pica::combiner_config(g, c) == pica::kNumRegs;
}

Module combiner_module(const pica::Combiner& c, const pica::VshConfig& v, uint32_t alpha,
                       uint32_t count, bool w_buffer) {
  uint32_t units = 0;
  for (uint32_t n = 0; n < 3; ++n)
    if (c.sources >> (pica::kSrcTexture0 + n) & 1) units |= 1u << n;
  static char textures[pica::kTexunitGlslMax];
  CHECK(pica::texunit_glsl(c, v, units, textures, sizeof textures));
  char* source = nullptr;
  CHECK(pica::combiner_glsl(c, v, textures, &source, uint8_t(alpha), uint8_t(count), w_buffer) ==
        pica::kNumRegs);
  Module m = must(Stage::kFragment, source);
  free(source);
  CHECK(m.writes_depth == w_buffer);
  CHECK(m.outputs.size() == 2 && m.outputs[0].location == 0 && m.outputs[1].location == 1);
  return m;
}

void combiners(const Module& vertex) {
  const pica::VshConfig v = full_map();
  uint32_t taken = 0, discards = 0;
  for (uint32_t tries = 0; taken < 160; ++tries) {
    CHECK(tries < 20000);
    pica::Combiner c;
    if (!random_combiner(&c)) continue;
    c.fog = rnd(3) == 0;
    const uint32_t alpha = taken % 8, count = taken % 5 == 0 ? pica::kCountTagged : 0;
    const Module m = combiner_module(c, v, alpha, count, taken % 7 == 0);
    if (m.discards) ++discards;
    CHECK(m.discards == (alpha != 1 || count != 0));
    if (taken % 8 == 0) CHECK(join(vertex, m));
    ++taken;
  }
  CHECK(discards > 0);
  // Lighting: each bit of the shape alone, then random shapes.
  for (uint32_t i = 0; i < 90; ++i) {
    pica::Combiner c;
    while (!random_combiner(&c)) {}
    uint32_t shape = pica::kLitPrimary;
    if (i < 26) shape |= 1u << i;
    else shape |= rnd(1u << 26);
    if (i % 2) shape |= pica::kLitSecondary | pica::kLitD0;
    // The table inputs lighting_check() takes are 0 to 3.
    shape &= ~(4u << pica::kLitSelShift | 4u << pica::kLitFrSelShift);
    if (shape & pica::kLitPoint) shape |= pica::kLitPositional;
    if (pica::lit_bump_unit(shape) == 3) shape &= ~(3u << pica::kLitBumpUnitShift);
    c.lit = true;
    c.lit_shape = shape;
    c.stage[0].src[0][0] = pica::kSrcFragPrimary;
    c.sources |= 1u << pica::kSrcFragPrimary;
    if (shape & pica::kLitSecondary) {
      c.stage[1].src[0][0] = pica::kSrcFragSecondary;
      c.sources |= 1u << pica::kSrcFragSecondary;
    } else {
      // Source 2 is read only where the shape has it (combiner_config()).
      for (pica::TevStage& t : c.stage)
        for (auto& half : t.src)
          for (uint8_t& x : half)
            if (x == pica::kSrcFragSecondary) x = pica::kSrcPrevious;
    }
    if (shape & pica::kLitBump)
      c.sources |= 1u << (pica::kSrcTexture0 + pica::lit_bump_unit(shape));
    c.fog = i % 3 == 0;
    const Module m = combiner_module(c, v, i % 8, 0, i % 4 == 0);
    if (i % 8 == 0) CHECK(join(vertex, m));
  }
  // The count of fragments with a factor of 0 (zero_factor()).
  {
    pica::Combiner c = {};
    c.unknown_rgb = true;
    c.lit = false;
    for (uint32_t i = 0; i < 6; ++i)
      for (uint32_t h = 0; h < 2; ++h) c.stage[i].scale[h] = 1;
    c.stage[0].combine[0] = 1;  // Modulate
    c.stage[0].src[0][0] = pica::kSrcFragPrimary;
    c.stage[0].src[0][1] = pica::kSrcPrimary;
    for (uint32_t i = 1; i < 6; ++i) c.stage[i].src[0][0] = c.stage[i].src[1][0] = pica::kSrcPrevious;
    c.zeros = 1u << pica::kSrcFragPrimary;
    c.sources = 1u << pica::kSrcPrimary | 1u << pica::kSrcPrevious;
    CHECK(pica::zero_factor(c, nullptr, nullptr));
    CHECK(combiner_module(c, v, 1, pica::kCountFactorNonZero, false).discards);
  }
}

// ---- the vertex translations

using namespace vt;

std::string translate(pica::Gpu& g, uint32_t* inputs) {
  pica::VshConfig cfg;
  CHECK(pica::vsh_config(g, &cfg) == pica::kNumRegs);
  char* source = nullptr;
  CHECK(pica::vsh_glsl(g, cfg, &source, inputs) == pica::kNumRegs);
  std::string s = source;
  free(source);
  return s;
}

void check_translation(const std::string& source, uint32_t inputs, Module* out) {
  const Module m = must(Stage::kVertex, source);
  CHECK(m.uniforms.size() == 3 && m.uniforms[0].name == "c" && m.uniforms[0].offset == 0 &&
        m.uniforms[0].count == 96 && m.uniforms[0].array && m.uniforms[1].name == "pica_b" &&
        m.uniforms[1].offset == 1536 && m.uniforms[2].name == "pica_depth" &&
        m.uniforms[2].offset == 1544 && m.uniform_bytes == 1552);
  for (const vkgl::Variable& in : m.inputs) CHECK(inputs >> in.location & 1);
  CHECK(m.outputs.size() == 7 && m.outputs[6].name == "pica_o6" && m.outputs[6].location == 6);
  // The captured form: the outputs and the position.
  static const char* const kNames[8] = {"pica_o0", "pica_o1", "pica_o2", "pica_o3",
                                        "pica_o4", "pica_o5", "pica_o6", "gl_Position"};
  std::vector<uint32_t> spirv;
  std::string log;
  CHECK(vkgl::capture(m, kNames, 8, &spirv, &log));
  const Words s{spirv};
  CHECK(s.decoration(s.named("pica_o1"), kOffset) == 16);
  dump(spirv);
  // The instanced variant.
  char* variant = vshader::instanced_source(source.c_str(), 8);
  CHECK(variant != nullptr);
  const Module i = must(Stage::kVertex, variant);
  free(variant);
  CHECK(i.blocks.size() == 1 && i.blocks[0].name == "pica_cb" && i.blocks[0].binding == 0 &&
        i.blocks[0].size == 8 * 96 * 16 && i.uniforms.size() == 2);
  if (out != nullptr) *out = m;
}

void random_program(pica::Gpu& g) {
  static const uint32_t kOps[] = {kAdd, kDp3, kDp4, kMul, kMax, kRcp, kRsq, kMova, kMov, 0x38};
  uint32_t code[17], d[32];
  for (uint32_t& x : d) x = desc(rnd(15) + 1, rnd(256), rnd(2), rnd(256), rnd(2), rnd(256), rnd(2));
  const uint32_t n = rnd(16) + 1;
  auto src5 = []() { return rnd(2) ? v(rnd(4)) : r(rnd(8)); };
  auto src7 = []() { return rnd(3) == 0 ? v(rnd(4)) : rnd(3) == 0 ? r(rnd(8)) : c(rnd(96)); };
  auto dst = []() { return rnd(2) ? o(rnd(7)) : r(rnd(8)); };
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t op = kOps[rnd(10)];
    code[i] = op == 0x38 ? mad(dst(), src5(), src7(), src5(), rnd(32), rnd(3))
                         : f1(op, dst(), src7(), src5(), rnd(32), rnd(3));
  }
  code[n] = kEnd;
  load(g, code, n + 1, d, 32);
  config(g, 0, 0, 7, kMap);
}

void vertex_shaders(Module* first) {
  for (uint32_t t = 0; t < 40; ++t) {
    pica::Gpu g;
    random_program(g);
    uint32_t inputs = 0;
    const std::string s = translate(g, &inputs);
    check_translation(s, inputs, t == 0 ? first : nullptr);
  }
  // Calls, a loop and conditions (tests/pica/g_vsh_ops.cpp's shapes).
  const uint32_t d[] = {desc(kAll)};
  {
    pica::Gpu g;
    const uint32_t code[] = {loop(0, 2), f1(kMov, r(1), c(10), 0, 0, 3),
                             f1(kAdd, r(0), r(0), r(1), 0), f1(kMov, o(0), r(0), 0, 0), kEnd};
    load(g, code, 5, d, 1);
    int_uniform(g, 0, 2, 1, 2);
    config(g, 0, 0, 7, kMap);
    uint32_t inputs = 0;
    const std::string s = translate(g, &inputs);
    check_translation(s, inputs, nullptr);
  }
  {
    pica::Gpu g;
    const uint32_t code[] = {
        call(8, 4), f1(kMov, o(0), r(0), 0, 0), kEnd,
        kNop,       kNop,                       kNop,
        kNop,       kNop,                       loop(1, 10),
        f1(kMov, r(1), c(20), 0, 0, 3),         f1(kAdd, r(0), r(0), r(1), 0),
        kNop};
    load(g, code, 12, d, 1);
    int_uniform(g, 1, 2, 1, 1);
    config(g, 0, 0, 7, kMap);
    uint32_t inputs = 0;
    const std::string s = translate(g, &inputs);
    check_translation(s, inputs, nullptr);
  }
  {
    pica::Gpu g;
    const uint32_t code[] = {cmp(2, 4, c(0), v(0), 0), ifc(1, 1, 0, 4, 1),
                             f1(kMov, o(0), c(1), 0, 0), f1(kMov, o(1), c(2), 0, 0),
                             f1(kMov, o(1), c(3), 0, 0), ifu(3, 7, 1),
                             f1(kMov, o(2), c(4), 0, 0), f1(kMov, o(3), c(5), 0, 0),
                             callc(2, 1, 1, 12, 1),      callu(2, 12, 1),
                             kEnd,                       kNop,
                             f1(kMov, o(4), c(6), 0, 0)};
    load(g, code, 13, d, 1);
    config(g, 0, 0, 7, kMap);
    uint32_t inputs = 0;
    const std::string s = translate(g, &inputs);
    check_translation(s, inputs, nullptr);
  }
}

// ---- reflection, join(), capture() and the stops on shaders written here

const char* const kVertexSource =
    "#version 310 es\n"
    "// uniform in a comment\n"
    "precision highp float;\n"
    "layout(location = 3) in vec2 pos;\n"
    "in vec4 extra;\n"
    "uniform float a; uniform vec3 b, more[2];\n"
    "uniform highp ivec4 n; uniform bool on;\n"
    "layout(std140, binding = 5) uniform named { vec4 rows[3]; float last; } block;\n"
    "flat out ivec2 whole;\n"
    "out vec2 uv, other;\n"
    "void main() {\n"
    "  uv = pos; other = pos * a; whole = ivec2(gl_VertexID, gl_InstanceID);\n"
    "  if (on) gl_Position = extra + block.rows[n.x] + vec4(b + more[1], block.last);\n"
    "  else gl_Position = vec4(pos, 0.0, 1.0);\n"
    "}\n";
const char* const kFragmentSource =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform highp usampler2D u; uniform highp isampler2D i;\n"
    "uniform sampler2D s;\n"
    "uniform float k[3];\n"
    "in vec2 other;\n"
    "flat in highp ivec2 whole;\n"
    "out vec4 colour;\n"
    "void main() {\n"
    "  if (k[2] > 1.0) discard;\n"
    "  colour = texture(s, other, k[0]) + vec4(texelFetch(u, whole, 0)) +\n"
    "           vec4(texelFetch(i, textureSize(i, 0), 0));\n"
    "}\n";

void reflection() {
  const Module v = must(Stage::kVertex, kVertexSource);
  CHECK(v.inputs.size() == 2 && v.inputs[0].name == "pos" && v.inputs[0].location == 3 &&
        v.inputs[0].type == GL_FLOAT_VEC2 && v.inputs[1].name == "extra" &&
        v.inputs[1].location == 0);
  const struct {
    const char* name;
    uint32_t type, count, offset, stride;
    bool array;
  } want[] = {{"a", GL_FLOAT, 1, 0, 4, false},       {"b", GL_FLOAT_VEC3, 1, 16, 12, false},
              {"more", GL_FLOAT_VEC3, 2, 32, 16, true}, {"n", GL_INT_VEC4, 1, 64, 16, false},
              {"on", GL_BOOL, 1, 80, 4, false}};
  CHECK(v.uniforms.size() == 5 && v.uniform_bytes == 96);
  for (size_t k = 0; k < 5; ++k) {
    const vkgl::Uniform& u = v.uniforms[k];
    CHECK(u.name == want[k].name && u.type == want[k].type && u.count == want[k].count &&
          u.offset == want[k].offset && u.stride == want[k].stride && u.array == want[k].array);
  }
  CHECK(v.blocks.size() == 1 && v.blocks[0].name == "named" && v.blocks[0].binding == 5 &&
        v.blocks[0].size == 64);
  CHECK(v.outputs.size() == 3 && v.outputs[0].name == "whole" &&
        v.outputs[0].type == GL_INT_VEC2 && v.outputs[2].name == "other" &&
        v.outputs[2].location == 2 && v.samplers.empty() && !v.discards && !v.writes_depth);

  const Module f = must(Stage::kFragment, kFragmentSource);
  CHECK(f.samplers.size() == 3 && f.samplers[0].name == "u" &&
        f.samplers[0].type == GL_UNSIGNED_INT_SAMPLER_2D && f.samplers[0].binding == 0 &&
        f.samplers[1].type == GL_INT_SAMPLER_2D && f.samplers[1].binding == 1 &&
        f.samplers[2].name == "s" && f.samplers[2].type == GL_SAMPLER_2D);
  CHECK(f.uniforms.size() == 1 && f.uniforms[0].count == 3 && f.uniforms[0].stride == 16 &&
        f.uniform_bytes == 48);
  CHECK(f.inputs.size() == 2 && f.discards && !f.writes_depth && f.outputs.size() == 1 &&
        f.outputs[0].location == 0);
  // other is at 2 and whole at 0 in the vertex stage, at 0 and 1 on their own.
  CHECK(f.inputs[0].location == 0 && join(v, f));

  std::string log;
  std::vector<uint32_t> spirv;
  const Module missing = must(Stage::kFragment,
                              "#version 310 es\nprecision mediump float;\nin vec2 uv;\n"
                              "in vec4 nothing;\nout vec4 c;\n"
                              "void main() { c = vec4(uv, nothing.xy); }\n");
  CHECK(!vkgl::join(v, missing, &spirv, &log) && log.find("nothing") != std::string::npos);
  const Module wrong = must(Stage::kFragment,
                            "#version 310 es\nprecision mediump float;\nin vec3 uv;\nout vec4 c;\n"
                            "void main() { c = vec4(uv, 1.0); }\n");
  CHECK(!vkgl::join(v, wrong, &spirv, &log) && log.find("uv") != std::string::npos);

  // capture(): the depth remap off, and what it refuses.
  const char* const names[] = {"gl_Position", "uv", "whole"};
  CHECK(vkgl::capture(v, names, 3, &spirv, &log));
  dump(spirv);
  const Words s{spirv};
  uint32_t remap = 0, off = 0;
  s.each(71, [&](const uint32_t* i, uint32_t) {
    if (i[2] == kSpecId && i[3] == vkgl::kDepthRemapConstant) remap = i[1];
  });
  s.each(49 /* OpSpecConstantFalse */, [&](const uint32_t* i, uint32_t) { off += i[2] == remap; });
  CHECK(remap != 0 && off == 1);
  CHECK(s.decoration(s.named("uv"), kOffset) == 16 && s.decoration(s.named("whole"), kOffset) == 24);
  const char* const unknown[] = {"uv", "nope"};
  CHECK(!vkgl::capture(v, unknown, 2, &spirv, &log) && log.find("nope") != std::string::npos);
  const char* const twice[] = {"uv", "uv"};
  CHECK(!vkgl::capture(v, twice, 2, &spirv, &log));
  CHECK(!vkgl::capture(v, twice, 0, &spirv, &log));
  CHECK(!vkgl::capture(f, names, 1, &spirv, &log));
}

void stops() {
  const struct {
    Stage stage;
    const char* body;
    const char* why;
  } cases[] = {
      {Stage::kVertex, "uniform sampler2D s; void main() { gl_Position = vec4(0.0); }", "sampler s"},
      {Stage::kFragment, "uniform mat4 m; void main() {}", "mat4"},
      {Stage::kFragment, "uniform sampler2D a,b,c,d,e; void main() {}", "more than 4"},
      {Stage::kFragment, "uniform sampler2D a[2]; void main() {}", "sampler array"},
      {Stage::kFragment, "layout(std140) uniform B { vec4 x; }; void main() {}", "fragment"},
      {Stage::kVertex, "layout(std140) uniform B { vec4 x; }; layout(std140) uniform C { vec4 y; };"
                       " void main() {}", "second uniform block"},
      {Stage::kVertex, "uniform B { vec4 x; }; void main() {}", "layout of uniform block"},
      {Stage::kVertex, "#define N 3\nvoid main() {}", "#define"},
      {Stage::kFragment, "layout(location = 2) uniform float x; void main() {}", "layout of uniform"},
      {Stage::kFragment, "uniform float x = 1.0; void main() {}", "initialiser"},
      {Stage::kVertex, "out float x[2]; void main() {}", "array x"},
      {Stage::kFragment, "precision mediump float; void main() { nothing(); }", "nothing"},
      {Stage::kFragment, "not glsl", "ERROR"},
  };
  for (const auto& c : cases) {
    Module m;
    std::string log;
    const std::string source = std::string("#version 310 es\n") + c.body + "\n";
    const bool ok = vkgl::compile(c.stage, source.c_str(), &m, &log);
    if (ok || log.find(c.why) == std::string::npos) printf("%s: %s\n", c.body, log.c_str());
    CHECK(!ok && log.find(c.why) != std::string::npos);
  }
  Module m;
  std::string log;
  CHECK(!vkgl::compile(Stage::kVertex, "void main() {}\n", &m, &log));
  CHECK(!vkgl::compile(Stage::kVertex, "#version 100\nvoid main() {}\n", &m, &log));
  CHECK(!vkgl::compile(Stage::kVertex, "", &m, &log));
  // Unfinished text does not run past its end.
  const std::string whole = std::string(kVertexSource);
  for (size_t n = 0; n < whole.size(); n += 7) vkgl::compile(Stage::kVertex, whole.substr(0, n).c_str(), &m, &log);
}

bool same(const Module& a, const Module& b) {
  std::vector<uint8_t> x, y;
  vkgl::write(a, &x);
  vkgl::write(b, &y);
  return x == y && a.spirv == b.spirv && a.uniforms.size() == b.uniforms.size() &&
         a.samplers.size() == b.samplers.size() && a.discards == b.discards &&
         a.writes_depth == b.writes_depth;
}

// The header write() makes (shader.cpp) with the payload's size and FNV-1a set for `b`.
void reseal(std::vector<uint8_t>* b) {
  const uint32_t n = uint32_t(b->size() - 20);
  uint64_t h = 0xCBF29CE484222325u;
  for (size_t i = 20; i < b->size(); ++i) h = (h ^ (*b)[i]) * 0x100000001B3u;
  for (int i = 0; i < 4; ++i) (*b)[8 + size_t(i)] = uint8_t(n >> (8 * i));
  for (int i = 0; i < 8; ++i) (*b)[12 + size_t(i)] = uint8_t(h >> (8 * i));
}

void bytes() {
  const Module v = must(Stage::kVertex, kVertexSource), f = must(Stage::kFragment, kFragmentSource);
  std::vector<uint8_t> b;
  vkgl::write(v, &b);
  const size_t first = b.size();
  vkgl::write(f, &b);  // two after another
  Module m;
  size_t used = 0;
  CHECK(vkgl::read(b.data(), b.size(), &m, &used) && used == first && same(m, v));
  CHECK(vkgl::read(b.data() + used, b.size() - used, &m, &used) && same(m, f));
  CHECK(m.samplers[2].name == "s" && m.inputs[1].name == "whole");
  b.resize(first);
  // Every truncation and every changed byte is refused; the exact size is allocated, so that
  // AddressSanitizer sees a read past it.
  for (size_t n = 0; n < b.size(); ++n) {
    std::vector<uint8_t> cut(b.begin(), b.begin() + long(n));
    CHECK(!vkgl::read(cut.data(), n, &m, &used));
  }
  for (size_t i = 0; i < b.size(); ++i) {
    std::vector<uint8_t> bad = b;
    bad[i] ^= uint8_t(1u << (i % 8));
    CHECK(!vkgl::read(bad.data(), bad.size(), &m, &used));
  }
  // Damage behind a right checksum: refused or taken, but never a read or write outside, in
  // read() or in what works on the module.
  uint32_t taken = 0;
  for (uint32_t t = 0; t < 4000; ++t) {
    std::vector<uint8_t> bad = b;
    for (uint32_t k = 0, n = 1 + rnd(4); k < n; ++k) {
      const size_t at = 20 + rnd(uint32_t(bad.size() - 20));
      if (rnd(2)) bad[at] = uint8_t(rnd(256));
      else
        for (size_t i = at; i < at + 4 && i < bad.size(); ++i) bad[i] = 0xFF;
    }
    if (t % 5 == 0) bad.resize(20 + rnd(uint32_t(bad.size() - 20)));
    reseal(&bad);
    if (!vkgl::read(bad.data(), bad.size(), &m, &used)) continue;
    ++taken;
    std::vector<uint32_t> spirv;
    std::string log;
    const char* const names[] = {"gl_Position", "uv"};
    vkgl::join(m, f, &spirv, &log);
    vkgl::join(v, m, &spirv, &log);
    vkgl::capture(m, names, 2, &spirv, &log);
  }
  CHECK(taken < 4000);
}

// compile() from several threads gives what it gives alone.
void threads() {
  const Module alone = must(Stage::kVertex, kVertexSource);
  std::vector<std::thread> t;
  bool ok[4] = {};
  for (int k = 0; k < 4; ++k)
    t.emplace_back([&, k] {
      for (int i = 0; i < 8; ++i) {
        Module m;
        std::string log;
        if (!vkgl::compile(Stage::kVertex, kVertexSource, &m, &log) || m.spirv != alone.spirv) return;
      }
      ok[k] = true;
    });
  for (std::thread& x : t) x.join();
  for (bool x : ok) CHECK(x);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_dir = argv[1];
  threads();  // first: glslang's setup from several threads at once
  reflection();
  stops();
  bytes();
  Module vertex;
  vertex_shaders(&vertex);
  combiners(vertex);
  file_shaders();
  printf("%u shaders compiled, %.2f ms each on average, %.2f ms at most; %u modules written\n",
         g_compiled, g_total_ms / g_compiled, g_max_ms, g_dumped);
  return pass("shader");
}
