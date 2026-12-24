// The replay's texture cache (runtime/pica/replay/textures.h) in a headless GLES 3.2 context,
// on textures we wrote: the rows uploaded so that GL's t = 0 is the last row in memory, every
// mipmap level from the bytes after the one before, the sampler of a unit's registers, a texture
// decoded once and reused, dropped by a write to any of its bytes and by the render targets'
// write-back to VRAM, and an ETC1 block the decoder refuses.
#include <GLES3/gl32.h>

#include <unistd.h>

#include "egl.h"
#include "glcompat.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"
#include "texture.h"
#include "textures.h"

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[targets::kFcramBytes];

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// Level `level` of GL texture `texture`, read back through a framebuffer: GL's rows from t = 0.
void read_level(GLuint texture, uint32_t level, uint32_t w, uint32_t h, uint8_t* out) {
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture,
                         GLint(level));
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  glReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, out);
  glDeleteFramebuffers(1, &fbo);
}

GLuint bound(uint32_t unit) {
  GLint t = 0;
  glActiveTexture(GL_TEXTURE0 + unit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
  glActiveTexture(GL_TEXTURE0);
  return GLuint(t);
}

// An 8x8 RGBA8 texture at `pa`: texel (x, y), y the row in memory, is R = 16x + y, G = 32y,
// B = 7, A = 0xFF, stored as the bytes A, B, G, R at the tiled index.
void rgba8(uint32_t pa) {
  for (uint32_t y = 0; y < 8; ++y)
    for (uint32_t x = 0; x < 8; ++x) {
      uint8_t* p = mem(pa) + 4 * pica::tiled_index(x, y, 8);
      p[0] = 0xFF, p[1] = 7, p[2] = uint8_t(32 * y), p[3] = uint8_t(16 * x + y);
    }
}

pica::TexUnit unit(uint32_t addr, uint32_t format, uint32_t w, uint32_t h, uint32_t levels) {
  pica::TexUnit t = {};
  t.addr = addr, t.format = format, t.width = w, t.height = h, t.levels = levels;
  for (uint32_t l = 0; l < levels; ++l)
    t.bytes += uint32_t(pica::texture_bytes(format, w >> l, h >> l));
  return t;
}

// The 16x16 RGBA8 colour buffer and D24S8 depth buffer of the write-back block.
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, 0x18020000 >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2}};

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  uint8_t px[32 * 16 * 4];

  {
    // A write can start on the second page of a texture or on the empty page before it.
    // Removing one texture leaves another on the same page to be found.
    textures::Cache pages;
    const pica::TexUnit over = unit(0x18041F80, pica::kTexRGBA8, 8, 8, 1);
    const pica::TexUnit near = unit(0x18041000, pica::kTexRGBA8, 8, 8, 1);
    CHECK(pages.bind(0, over, mem(over.addr)) == pica::kNumRegs);
    CHECK(pages.bind(1, near, mem(near.addr)) == pica::kNumRegs);
    CHECK(pages.made_from(0x18042000, 4) && pages.made_from(0x18041F00, 0x200));
    pages.written(0x18042000, 4);
    CHECK(pages.size() == 1);
    CHECK(pages.made_from(0x18041000, 1) && !pages.made_from(0x18042000, 4));
    pages.written(0x18040000, 0x1001);
    CHECK(pages.size() == 0 && !pages.made_from(0x18040000, 0x4000));

    // More overlapping views than a page counter can hold. After all but the last go,
    // the last must still be found, including by its final byte.
    for (uint32_t i = 0; i < 256; ++i) {
      const auto t = unit(near.addr + 8 * i, pica::kTexRGBA8, 8, 8, 1);
      CHECK(pages.bind(0, t, mem(t.addr)) == pica::kNumRegs);
    }
    CHECK(pages.size() == 256 && pages.made_from(near.addr, 1));
    pages.written(near.addr, 255 * 8);
    const uint32_t end = near.addr + 255 * 8 + near.bytes;
    CHECK(pages.size() == 1 && pages.made_from(end - 1, 1) && !pages.made_from(end, 1));
    pages.written(end - 1, 1);
    CHECK(pages.size() == 0);
  }

  // An 8x8 RGBA8 texture: GL's row r is the memory's row 7 - r; decoded once, then reused.
  {
    textures::Cache cache;
    rgba8(0x18040000);
    const pica::TexUnit t = unit(0x18040000, pica::kTexRGBA8, 8, 8, 1);
    CHECK(cache.bind(1, t, mem(t.addr)) == pica::kNumRegs);
    CHECK(cache.size() == 1 && cache.decodes() == 1 && bound(1) != 0);
    read_level(bound(1), 0, 8, 8, px);
    for (uint32_t r = 0; r < 8; ++r)
      for (uint32_t x = 0; x < 8; ++x) {
        const uint8_t* q = px + 4 * (8 * r + x);
        CHECK(q[0] == 16 * x + (7 - r) && q[1] == 32 * (7 - r) && q[2] == 7 && q[3] == 0xFF);
      }
    CHECK(cache.bind(1, t, mem(t.addr)) == pica::kNumRegs && cache.decodes() == 1);
    // Another size at the same address is another texture.
    const pica::TexUnit tall = unit(0x18040000, pica::kTexRGBA8, 8, 16, 1);
    CHECK(cache.bind(0, tall, mem(t.addr)) == pica::kNumRegs);
    CHECK(cache.size() == 2 && cache.decodes() == 2);
    CHECK(cache.made_from(0x18040000, 1) && cache.made_from(0x18040000 + 8 * 16 * 4 - 1, 1));
    CHECK(!cache.made_from(0x18040000 - 4, 4) && !cache.made_from(0x18040000 + 8 * 16 * 4, 4));
    // Writes next to the textures keep them; one inside the 8x16 only drops it; the 8x8's last
    // byte drops the 8x8; after a decode again, its first byte too.
    cache.written(0x18040000 - 4, 4);
    cache.written(0x18040000 + 8 * 16 * 4, 16);
    CHECK(cache.size() == 2);
    cache.written(0x18040000 + 300, 4);
    CHECK(cache.size() == 1);
    cache.written(0x18040000 + 8 * 8 * 4 - 1, 1);
    CHECK(cache.size() == 0);
    mem(0x18040000)[3] = 0x99;  // texel (0, 0)'s red: GL's row 7
    CHECK(cache.bind(1, t, mem(t.addr)) == pica::kNumRegs && cache.decodes() == 3);
    read_level(bound(1), 0, 8, 8, px);
    CHECK(px[4 * 56] == 0x99);
    cache.written(0x18040000, 1);
    CHECK(cache.size() == 0);

    // A sampler setup (linear, mipmaps linear, repeat, 3 levels of a 32x16 RGB565), level 1 the
    // 16x8 after level 0's bytes, level 2 the 8x4 ... too small: two.
    pica::TexUnit m = unit(0x20100000, pica::kTexRGB565, 32, 16, 2);
    m.mag_linear = m.min_linear = m.mip_linear = true;
    m.wrap_s = pica::kWrapRepeat, m.wrap_t = pica::kWrapMirror, m.min_level = 1;
    uint8_t* src = fcram + 0x100000;
    for (uint32_t i = 0; i < 32 * 16; ++i) src[2 * i] = 0x00, src[2 * i + 1] = 0xF8;  // red
    for (uint32_t i = 0; i < 16 * 8; ++i) src[1024 + 2 * i] = 0x1F, src[1024 + 2 * i + 1] = 0;
    CHECK(cache.bind(2, m, src) == pica::kNumRegs);
    read_level(bound(2), 1, 16, 8, px);
    CHECK(px[0] == 0 && px[1] == 0 && px[2] == 0xFF && px[4 * 127 + 2] == 0xFF);
    read_level(bound(2), 0, 32, 16, px);
    CHECK(px[0] == 0xFF && px[2] == 0);
    GLint s = 0, value = 0;
    glActiveTexture(GL_TEXTURE2);
    glGetIntegerv(GL_SAMPLER_BINDING, &s);
    glActiveTexture(GL_TEXTURE0);
    CHECK(s != 0);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_MIN_FILTER, &value);
    CHECK(value == GL_LINEAR_MIPMAP_LINEAR);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_MAG_FILTER, &value);
    CHECK(value == GL_LINEAR);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_WRAP_S, &value);
    CHECK(value == GL_REPEAT);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_WRAP_T, &value);
    CHECK(value == GL_MIRRORED_REPEAT);
    float lod[2];
    glGetSamplerParameterfv(GLuint(s), GL_TEXTURE_MIN_LOD, &lod[0]);
    glGetSamplerParameterfv(GLuint(s), GL_TEXTURE_MAX_LOD, &lod[1]);
    CHECK(lod[0] == 1.0f && lod[1] == 1.0f);
    glBindTexture(GL_TEXTURE_2D, bound(2));
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &value);
    CHECK(value == 1);
    // Nearest, nearest mipmaps, clamp to edge.
    m.mag_linear = m.min_linear = m.mip_linear = false;
    m.wrap_s = m.wrap_t = pica::kWrapEdge;
    CHECK(cache.bind(2, m, src) == pica::kNumRegs && cache.decodes() == 4);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_MIN_FILTER, &value);
    CHECK(value == GL_NEAREST_MIPMAP_NEAREST);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_WRAP_S, &value);
    CHECK(value == GL_CLAMP_TO_EDGE);

    // Clamp to border on S: CLAMP_TO_BORDER where the context has it, else CLAMP_TO_EDGE for the
    // shader fallback; the border colour is sampler state on both paths (texunit_glsl()'s
    // uniform uses the same value when there is no GL border clamp).
    m.wrap_s = pica::kWrapBorder;
    m.wrap_t = pica::kWrapEdge;
    const float border1[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    memcpy(m.border_colour, border1, sizeof border1);
    const uint32_t before_border = cache.sampler_calls();
    CHECK(cache.bind(2, m, src) == pica::kNumRegs);
    CHECK(cache.sampler_calls() == before_border + 1);
    glGetSamplerParameteriv(GLuint(s), GL_TEXTURE_WRAP_S, &value);
    CHECK(value == (glcompat::border_clamp() ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE));
    if (glcompat::border_clamp()) {
      float got[4] = {};
      glGetSamplerParameterfv(GLuint(s), GL_TEXTURE_BORDER_COLOR, got);
      for (int k = 0; k < 4; ++k) CHECK(got[k] == border1[k]);
    }
    // The same setup again sends nothing; another border colour is one sampler state change.
    CHECK(cache.bind(2, m, src) == pica::kNumRegs);
    CHECK(cache.sampler_calls() == before_border + 1);
    m.border_colour[1] = 0.375f;
    CHECK(cache.bind(2, m, src) == pica::kNumRegs);
    CHECK(cache.sampler_calls() == before_border + 2);
    if (glcompat::border_clamp()) {
      float got[4] = {};
      glGetSamplerParameterfv(GLuint(s), GL_TEXTURE_BORDER_COLOR, got);
      CHECK(got[0] == border1[0] && got[1] == 0.375f && got[2] == border1[2] &&
            got[3] == border1[3]);
    }

    // An ETC1 block in differential mode whose red leaves 0..31 (31 + 1): refused, not kept.
    uint8_t* e = fcram + 0x200000;
    memset(e, 0, 32);
    e[7] = 0xF9;  // red 31, delta +1
    e[4] = 0x02;  // the diff bit (bit 33)
    const uint32_t held = cache.size();
    CHECK(cache.bind(0, unit(0x20200000, pica::kTexETC1, 8, 8, 1), e) == 0x085);
    CHECK(cache.bind(1, unit(0x20200000, pica::kTexETC1, 8, 8, 1), e) == 0x095);
    CHECK(cache.size() == held && glGetError() == GL_NO_ERROR);
  }

  // set_uniforms sets each active sampler uniform to its texture unit and pica_bias[0..2].
  {
    const char* const vsrc = "#version 310 es\nvoid main() { gl_Position = vec4(0.0); }\n";
    const char* const fsrc =
        "#version 310 es\nprecision highp float;\n"
        "uniform sampler2D pica_sampler0;\nuniform sampler2D pica_sampler1;\n"
        "uniform sampler2D pica_sampler2;\nuniform float pica_bias[3];\nout vec4 o;\n"
        "void main() {\n"
        "  o = texture(pica_sampler0, vec2(pica_bias[0], pica_bias[1])) +\n"
        "      texture(pica_sampler1, vec2(pica_bias[2])) +\n"
        "      texture(pica_sampler2, vec2(0.0)) + vec4(pica_bias[2]);\n}\n";
    const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(vs, 1, &vsrc, nullptr);
    glCompileShader(vs);
    GLint ok = 0;
    glGetShaderiv(vs, GL_COMPILE_STATUS, &ok);
    CHECK(ok == GL_TRUE);
    const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(fs, 1, &fsrc, nullptr);
    glCompileShader(fs);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    CHECK(ok == GL_TRUE);
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    CHECK(ok == GL_TRUE);
    glUseProgram(prog);
    const GLint loc0 = glGetUniformLocation(prog, "pica_sampler0");
    const GLint loc1 = glGetUniformLocation(prog, "pica_sampler1");
    const GLint loc2 = glGetUniformLocation(prog, "pica_sampler2");
    CHECK(loc0 >= 0 && loc1 >= 0 && loc2 >= 0);
    glUniform1i(loc2, 5);
    const float bias[3] = {0.25f, -0.5f, 1.25f};
    textures::set_uniforms(prog, 0x3, bias);
    GLint v = -1;
    glGetUniformiv(prog, loc0, &v);
    CHECK(v == 0);
    glGetUniformiv(prog, loc1, &v);
    CHECK(v == 1);
    glGetUniformiv(prog, loc2, &v);
    CHECK(v == 5);  // unit 2 is not in `units`
    for (int i = 0; i < 3; ++i) {
      char name[16];
      snprintf(name, sizeof name, "pica_bias[%d]", i);
      const GLint loc = glGetUniformLocation(prog, name);
      CHECK(loc >= 0);
      GLfloat got = 0.0f;
      glGetUniformfv(prog, loc, &got);
      CHECK(got == bias[i]);
    }
    glUseProgram(0);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glDeleteProgram(prog);
    CHECK(glGetError() == GL_NO_ERROR);
  }

  // The render targets' write-back drops a texture decoded from those bytes: a 16x16 colour
  // buffer cleared to green and flushed is what the texture shows once synced.
  {
    targets::Targets tg(vram);
    textures::Cache cache;
    tg.watch(&cache);
    memset(mem(0x18020000), 0, 16 * 16 * 4);
    const pica::TexUnit t = unit(0x18020000, pica::kTexRGBA8, 16, 16, 1);
    CHECK(cache.bind(0, t, mem(t.addr)) == pica::kNumRegs && cache.size() == 1);
    pica::Gpu g;
    for (uint32_t i = 0; i < 11; ++i) put(g, kSetup[i][0], kSetup[i][1]);
    CHECK(tg.bind(g) == pica::kNumRegs);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    // One red pixel at window (3, 12): the buffer's rows and the texture's are counted alike,
    // so the texture shows it at GL's (3, 12) too.
    glEnable(GL_SCISSOR_TEST);
    glScissor(3, 12, 1, 1);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    uint32_t stop = 0;
    CHECK(tg.flush(g, &stop));
    CHECK(cache.size() == 1);  // the flush writes nothing to VRAM yet
    CHECK(tg.sync(t.addr, t.bytes, false) && cache.size() == 0);
    CHECK(cache.bind(0, t, mem(t.addr)) == pica::kNumRegs && cache.decodes() == 2);
    read_level(bound(0), 0, 16, 16, px);
    for (uint32_t i = 0; i < 16 * 16; ++i) {
      const bool red = i == 12 * 16 + 3;
      const uint8_t* q = px + 4 * i;
      CHECK(q[0] == (red ? 0xFF : 0) && q[1] == (red ? 0 : 0xFF) && q[2] == 0 && q[3] == 0xFF);
    }
    tg.watch(nullptr);
  }

  // A texture decoded for unit 1 leaves unit 0's binding as it was: unit 0 bound first (a
  // miss), then unit 1 a miss too, as a draw binds them in turn.
  {
    textures::Cache cache;
    memset(mem(0x18040000), 0x11, 8 * 8 * 4);
    memset(mem(0x18041000), 0x22, 8 * 8 * 4);
    const pica::TexUnit a = unit(0x18040000, pica::kTexRGBA8, 8, 8, 1);
    const pica::TexUnit b = unit(0x18041000, pica::kTexRGBA8, 8, 8, 1);
    GLint zero = 0, one = 0;
    CHECK(cache.bind(0, a, mem(a.addr)) == pica::kNumRegs);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &zero);
    CHECK(cache.bind(1, b, mem(b.addr)) == pica::kNumRegs && cache.decodes() == 2);
    GLint after = 0;
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &after);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &one);
    glActiveTexture(GL_TEXTURE0);
    if (after != zero) printf("unit 0 holds texture %d, bound %d; unit 1 %d\n", after, zero, one);
    CHECK(zero != 0 && after == zero && one != 0 && one != zero);
  }
  // profile.h's TexMiss: with tex_slow_ns 1 ns every miss is kept, with its texture, its decode
  // and GL parts within its whole, and the thread's rusage; a hit is not; with tex_slow_ns 0
  // nothing is. The memory counters are read when /proc has them.
  {
    textures::Cache cache;
    rgba8(0x18050000);
    const pica::TexUnit a = unit(0x18050000, pica::kTexRGBA8, 8, 8, 1);
    const pica::TexUnit b = unit(0x18051000, pica::kTexRGBA8, 16, 16, 2);
    profile::tex_slow_ns = 0;
    profile::tex_slow_n = profile::tex_slow_lost = 0;
    CHECK(cache.bind(0, b, mem(b.addr)) == pica::kNumRegs && profile::tex_slow_n == 0);
    profile::tex_slow_ns = 1;
    profile::tex_mem_each = true;
    CHECK(cache.bind(0, a, mem(a.addr)) == pica::kNumRegs && profile::tex_slow_n == 1);
    CHECK(cache.bind(0, a, mem(a.addr)) == pica::kNumRegs && profile::tex_slow_n == 1);  // a hit
    cache.written(b.addr, 4);
    profile::tex_mem_each = false;
    profile::tex_mem_mark();
    CHECK(cache.bind(1, b, mem(b.addr)) == pica::kNumRegs && profile::tex_slow_n == 2);
    const profile::TexMiss& m = profile::tex_slow[0];
    const profile::TexMiss& k = profile::tex_slow[1];
    CHECK(m.addr == a.addr && m.format == pica::kTexRGBA8 && m.width == 8 && m.height == 8 &&
          m.levels == 1 && m.bytes == 256 && m.mem_each);
    CHECK(k.addr == b.addr && k.width == 16 && k.height == 16 && k.levels == 2 &&
          k.bytes == 16 * 16 * 4 + 8 * 8 * 4 && !k.mem_each);
    const profile::TexMiss* const both[] = {&m, &k};
    for (const profile::TexMiss* x : both) {
      CHECK(x->decode_ns > 0 && x->gl_ns > 0 && x->decode_ns + x->gl_ns <= x->total_ns);
      CHECK(x->storage_ns > 0 && x->storage_ns < x->gl_ns);
      CHECK(x->minflt >= 0 && x->majflt >= 0 && x->user_ms >= 0 && x->sys_ms >= 0);
    }
    profile::MemStat probe;
    profile::memstat_read(&probe);
    const bool proc = access("/proc/pressure/memory", R_OK) == 0;
    CHECK(probe.ok == proc && m.after.ok == proc && k.before.ok == proc);
    if (proc) CHECK(probe.fault >= m.after.fault && m.after.fault >= m.before.fault &&
                    probe.free_pages > 0);
    char line[700];
    profile::format_tex_miss(line, sizeof line, k);
    printf("%s\n", line);
    static const char kHead[] =
        "TEXMISS addr 0x18051000 format 0 16x16 levels 2 bytes 1280: ms total ";
    CHECK(strncmp(line, kHead, sizeof kHead - 1) == 0);
    CHECK(strstr(line, proc ? "; memory since the mark: psi some " : "; memory not read") !=
          nullptr);
    profile::tex_slow_ns = 0;
  }
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("textures");
}
