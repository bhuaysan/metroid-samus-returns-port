// The combiner's GLSL ES translation (runtime/pica/combiner.h, replay/fshader.h) run by GL in a
// headless GLES 3.2 context and compared with the reference evaluator combiner_run() (whose
// results t_combiner pins by hand): 1000 six-stage setups drawn from a fixed seed, each drawn
// into a 1x1 RGBA8 target with a random alpha test, whose result is computed here apart from
// runtime/pica. Then draws through the pipeline into the colour buffer, the program cache (a
// constant is a uniform, a combine another program), a blend and the alpha test through the
// pipeline, a draw with the alpha test Never that is not drawn, and the stops of the fragment
// stage in their order.
#include "egl.h"
#include "glsl_test.h"
#include "pipeline.h"
#include "profile.h"

using namespace vt;

namespace {

// A vertex shader for the setups: one triangle over the target, colour and texels as uniforms.
const char* const kVs =
    "#version 310 es\n"
    "uniform vec4 colour;\n"
    "out vec4 pica_o0;\n"
    "void main() {\n"
    "  pica_o0 = colour;\n"
    "  gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0,\n"
    "                     1.0);\n"
    "}\n";
const char* const kTextures =
    "uniform vec4 pica_t[3];\n"
    "vec4 pica_texture0() { return pica_t[0]; }\n"
    "vec4 pica_texture1() { return pica_t[1]; }\n"
    "vec4 pica_texture2() { return pica_t[2]; }\n";

// A random setup: per stage and half, sources from those implemented (previous not in stage 0),
// listed operands, the implemented combines, scales 1x-4x, a random constant. With `buffer` the
// previous buffer (13) is a source too, outside stage 0, and the buffer inputs
// (TEXENV_UPDATE_BUFFER bits 8-15) and the buffer colour are random. With `dot3`, a third of the
// stages' RGB halves are Dot3 RGB (6) instead (GL_DOT3_RGB,
// https://registry.khronos.org/OpenGL-Refpages/es1.1/xhtml/glTexEnv.xml).
void random_setup(pica::Gpu& g, bool buffer = false, bool dot3 = false) {
  static const uint32_t kSrc[] = {0, 3, 4, 5, 14, 15, 13};
  static const uint32_t kRgbOp[] = {0, 1, 2, 3, 4, 5, 8, 9, 12, 13};
  static const uint32_t kComb[] = {0, 1, 2, 3, 4, 5, 8, 9};
  for (uint32_t i = 0; i < 6; ++i) {
    uint32_t src = 0, op = 0, comb = 0, scale = 0;
    for (uint32_t h = 0; h < 2; ++h) {
      for (uint32_t k = 0; k < 3; ++k) {
        src |= kSrc[rnd(i == 0 ? 5 : buffer ? 7 : 6)] << (16 * h + 4 * k);
        op |= h == 0 ? kRgbOp[rnd(10)] << (4 * k) : rnd(8) << (12 + 4 * k);
      }
      comb |= kComb[rnd(8)] << (16 * h);
      scale |= rnd(3) << (16 * h);
    }
    if (dot3 && rnd(3) == 0) comb = (comb & 0xFFFF0000u) | 6;
    const uint32_t b = pica::texenv_reg(i);
    put(g, b, src);
    put(g, b + 1, op);
    put(g, b + 2, comb);
    put(g, b + 3, rnd(256) | rnd(256) << 8 | rnd(256) << 16 | rnd(256) << 24);
    put(g, b + 4, scale);
  }
  if (buffer) {
    put(g, 0x0E0, rnd(256) << 8);
    put(g, 0x0FD, rnd(256) | rnd(256) << 8 | rnd(256) << 16 | rnd(256) << 24);
  }
}

GLuint compile(GLenum kind, const char* source) {
  const GLuint s = glCreateShader(kind);
  glShaderSource(s, 1, &source, nullptr);
  glCompileShader(s);
  GLint ok = GL_FALSE;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[1024] = "";
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    printf("compile: %s\n%s\n", log, source);
  }
  CHECK(ok == GL_TRUE);
  return s;
}

// The 1x1 target's colour before each setup: what a discarded fragment leaves.
const uint8_t kClear[4] = {0x5A, 0x3C, 0xA5, 0xC3};

// 8 bits of a value in 0..1 as GL writes it, and whether GL's byte is within 1 of it.
bool close(uint8_t got, float want) {
  const int w = int(want * 255.0f + 0.5f);
  return got + 1 >= w && got <= w + 1;
}

// The draw of g_glsl with two float x4 arrays (position v0, colour v1) of a quad over a 16x16
// RGBA8/D24S8 target, colour writes on, no depth test or write; the program MOV o0, v0; MOV o1,
// v1; END with o0 the position and o1 the colour; and fragment operations that leave the colour
// as the combiner gives it.
uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
constexpr uint32_t kColour = 0x18020000;
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, kColour >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
    {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
    {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
    {0x041, 0x420000}, {0x043, 0x420000}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x0F00},
    {0x100, 0x00E40100}, {0x101, 0x01010000}};
const uint16_t kQuad[6] = {0, 1, 2, 0, 2, 3};

void draw(pica::Gpu& g, pipeline::Pipeline& p) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  const uint32_t code[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  config(g, 0, 0, 2, kMap);
}

void go(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

// Every pixel of the bound colour buffer within 1 of `want` (R, G, B, A in 0..1).
bool filled(const float want[4]) {
  uint8_t px[16 * 16 * 4];
  glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px);
  for (uint32_t i = 0; i < sizeof px; ++i)
    if (!close(px[i], want[i % 4])) {
      printf("pixel %u channel %u: %u, want %.4f\n", i / 4, i % 4, px[i], want[i % 4] * 255);
      return false;
    }
  return true;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // 1000 setups: the translation, compiled with kVs and kTextures, against combiner_run(); setups
  // 600-999 with the combiner buffer, 800-999 with Dot3 RGB stages too.
  {
    const GLuint vs = compile(GL_VERTEX_SHADER, kVs);
    GLuint fbo, rb, vao;
    glGenFramebuffers(1, &fbo);
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DITHER);
    pica::VshConfig v = {};
    v.semantics = 0xF0F;
    v.outputs = 1;  // kVs's pica_o0
    for (uint8_t k = 0; k < 4; ++k) v.colour[k] = k;
    uint32_t kept_n = 0, buffered = 0, dotted = 0;
    for (uint32_t t = 0; t < 1000; ++t) {
      pica::Gpu g;
      random_setup(g, t >= 600, t >= 800);  // 200 more with the buffer
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      for (const pica::TevStage& s : c.stage) dotted += s.combine[0] == 6;
      const uint8_t func = uint8_t(rnd(8)), ref = uint8_t(rnd(256));
      char* source = nullptr;
      CHECK(pica::combiner_glsl(c, v, kTextures, &source, func) == pica::kNumRegs);
      const GLuint fs = compile(GL_FRAGMENT_SHADER, source);
      free(source);
      const GLuint prog = glCreateProgram();
      glAttachShader(prog, vs);
      glAttachShader(prog, fs);
      glLinkProgram(prog);
      GLint ok = GL_FALSE;
      glGetProgramiv(prog, GL_LINK_STATUS, &ok);
      CHECK(ok == GL_TRUE);
      glUseProgram(prog);
      float primary[4], texel[3][4], want[4];
      for (float& x : primary) x = float(rnd(1501)) / 1000.0f - 0.25f;  // -0.25 .. 1.25
      for (auto& tx : texel)
        for (float& x : tx) x = float(rnd(256)) / 255.0f;
      glUniform4fv(glGetUniformLocation(prog, "colour"), 1, primary);
      glUniform4fv(glGetUniformLocation(prog, "pica_t"), 3, &texel[0][0]);
      fshader::set_uniforms(prog, c);
      glUniform1f(glGetUniformLocation(prog, "pica_alpha_ref"), float(ref));
      glClearColor(kClear[0] / 255.0f, kClear[1] / 255.0f, kClear[2] / 255.0f, kClear[3] / 255.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      pica::combiner_run(c, primary, texel, want);
      buffered += c.sources >> pica::kSrcPreviousBuffer & 1;
      glDeleteProgram(prog);
      glDeleteShader(fs);
      // The alpha test on the 8-bit alpha; an alpha within 0.01 of a rounding step is
      // not judged, since float differences may round it either way.
      const float a = want[3] * 255.0f;
      if (fabsf(a - floorf(a) - 0.5f) < 0.01f) continue;
      const int a8 = int(a + 0.5f);
      const bool kept = func == 1 || (func == 2 && a8 == ref) || (func == 3 && a8 != ref) ||
                        (func == 4 && a8 < ref) || (func == 5 && a8 <= ref) ||
                        (func == 6 && a8 > ref) || (func == 7 && a8 >= ref);
      kept_n += kept;
      for (uint32_t k = 0; k < 4; ++k)
        if (kept ? !close(px[k], want[k]) : px[k] != kClear[k]) {
          printf("setup %u channel %u: GL %u, reference %.4f, alpha test %u ref %u: %s\n", t, k,
                 px[k], want[k] * 255, func, ref, kept ? "kept" : "discarded");
          CHECK(false);
        }
    }
    // Both outcomes of the test were seen often.
    printf("alpha test: %u of 1000 kept; %u setups read the buffer; %u Dot3 RGB stages\n", kept_n,
           buffered, dotted);
    CHECK(kept_n > 250 && kept_n < 750 && buffered > 300 && dotted > 300);

    // Stage 0 Previous (source 15) reads source value 3, texture 0, in both halves (3dbrew
    // "Using Previous (15) as a source in the first TEV stage returns the value of source 3",
    // read as source value 3; measured in Azahar: alpha Replace of Previous with texture unit 0
    // on equals texture 0's alpha; with unit 0 off it reads (0, 0, 0, 0) like source 3 by the
    // disabled-texture assumption in runtime/pica/combiner.h, not measured). ASSUMPTION: the RGB
    // half follows the same rule as the alpha half measured here; flips if a 3DS frame with
    // Previous in stage 0's RGB differs from Azahar's.
    {
      struct Case {
        uint32_t src, op, comb, colour;
        bool unit0;
        float texel[4];
        uint8_t want[4];
      } cases[] = {
          {0x0EEF0EEE, 0, 0, 0xFF8040E0, true, {64 / 255.0f, 128 / 255.0f, 192 / 255.0f,
                                                102 / 255.0f}, {0xE0, 0x40, 0x80, 102}},
          {0x0FFF0FFF, 0, 0, 0, false, {0.5f, 0.5f, 0.5f, 0.5f}, {0, 0, 0, 0}},
          {0x0EEE0EEF, 0, 1, 0xFF808080, true, {0.5f, 0.25f, 0.75f, 0.4f}, {64, 32, 96, 255}},
      };
      for (const Case& k : cases) {
        pica::Gpu g;
        put(g, 0x080, 0x407);
        put(g, 0x0C0, k.src);
        put(g, 0x0C1, k.op);
        put(g, 0x0C2, k.comb);
        put(g, 0x0C3, k.colour);
        put(g, 0x0C4, 0);
        for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
        if (!k.unit0) put(g, 0x080, 0);
        pica::Combiner c;
        CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
        char* source = nullptr;
        CHECK(pica::combiner_glsl(c, v, kTextures, &source, 1) == pica::kNumRegs);
        const GLuint fs = compile(GL_FRAGMENT_SHADER, source);
        free(source);
        const GLuint prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glLinkProgram(prog);
        GLint ok = GL_FALSE;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        CHECK(ok == GL_TRUE);
        glUseProgram(prog);
        float texel[3][4] = {{k.texel[0], k.texel[1], k.texel[2], k.texel[3]}, {}, {}};
        glUniform4fv(glGetUniformLocation(prog, "pica_t"), 3, &texel[0][0]);
        fshader::set_uniforms(prog, c);
        glClearColor(kClear[0] / 255.0f, kClear[1] / 255.0f, kClear[2] / 255.0f,
                     kClear[3] / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t px[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        for (uint32_t n = 0; n < 4; ++n)
          if (px[n] != k.want[n]) printf("stage 0 previous case%u channel %u: %u, want %u\n",
                                         unsigned(&k - cases), n, px[n], k.want[n]);
        CHECK(px[0] == k.want[0] && px[1] == k.want[1] && px[2] == k.want[2] &&
              px[3] == k.want[3]);
        glDeleteProgram(prog);
        glDeleteShader(fs);
      }
    }

    // The game's glow (combiner_config): stage 0 Replace of texture 0, stage 1 texture 1 times
    // a constant 0x80, stage 2 RGB Add of Previous and the buffer, TEXENV_UPDATE_BUFFER bits 8
    // and 9. Stage 2 reads stage 0's result, so the pixel is texture 0 plus half of texture 1.
    {
      pica::Gpu g;
      put(g, 0x080, 0x003);
      for (uint32_t i = 0; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
      put(g, pica::texenv_reg(0), 0x00030003);
      put(g, pica::texenv_reg(1), 0x00E400E4);
      put(g, pica::texenv_reg(1) + 2, 0x00010001);
      put(g, pica::texenv_reg(1) + 3, 0x80808080);
      put(g, pica::texenv_reg(2), 0x000F00DF);
      put(g, pica::texenv_reg(2) + 2, 0x00000002);
      put(g, 0x0E0, 0x300);
      pica::Combiner c;
      CHECK(pica::combiner_config(g, &c) == pica::kNumRegs);
      char* source = nullptr;
      CHECK(pica::combiner_glsl(c, v, kTextures, &source, 1) == pica::kNumRegs);
      const GLuint fs = compile(GL_FRAGMENT_SHADER, source);
      free(source);
      const GLuint prog = glCreateProgram();
      glAttachShader(prog, vs);
      glAttachShader(prog, fs);
      glLinkProgram(prog);
      GLint ok = GL_FALSE;
      glGetProgramiv(prog, GL_LINK_STATUS, &ok);
      CHECK(ok == GL_TRUE);
      glUseProgram(prog);
      const float texel[3][4] = {{160 / 255.0f, 96 / 255.0f, 32 / 255.0f, 1},
                                 {32 / 255.0f, 64 / 255.0f, 192 / 255.0f, 1},
                                 {}};
      glUniform4fv(glGetUniformLocation(prog, "pica_t"), 3, &texel[0][0]);
      fshader::set_uniforms(prog, c);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 3);
      uint8_t px[4];
      glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      float want[4];
      const float primary[4] = {};
      pica::combiner_run(c, primary, texel, want);
      // 160 + 32 * 128/255, 96 + 64 * 128/255, 32 + 192 * 128/255; alpha stage 1's, 1 * 128/255.
      const int rgba[4] = {176, 128, 128, 128};
      for (uint32_t n = 0; n < 4; ++n) {
        if (abs(int(px[n]) - rgba[n]) > 1) printf("glow channel %u: %u, want %d\n", n, px[n], rgba[n]);
        CHECK(abs(int(px[n]) - rgba[n]) <= 1 && close(px[n], want[n]));
      }
      glDeleteProgram(prog);
      glDeleteShader(fs);
    }
    glDeleteShader(vs);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &rb);
    glDeleteFramebuffers(1, &fbo);
    CHECK(glGetError() == GL_NO_ERROR);
  }

  // Through the pipeline: the quad's colour (0.2, 0.4, 0.6, 0.8) times constant 0x80 on every
  // channel, 2x on RGB, then stages 1-5 passing it on: every pixel of the colour buffer. The
  // memory: the indices, the quad at z -0.5 (depth 0.5).
  memcpy(vram + (0x18010100 - pica::kVramPhysical), kQuad, sizeof kQuad);
  const float quad[4][8] = {{-1, -1, -0.5f, 1, 0.2f, 0.4f, 0.6f, 0.8f},
                            {1, -1, -0.5f, 1, 0.2f, 0.4f, 0.6f, 0.8f},
                            {1, 1, -0.5f, 1, 0.2f, 0.4f, 0.6f, 0.8f},
                            {-1, 1, -0.5f, 1, 0.2f, 0.4f, 0.6f, 0.8f}};
  memcpy(vram + (0x18010200 - pica::kVramPhysical), quad, sizeof quad);
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  const float k = 128 / 255.0f, modulated[4] = {0.4f * k, 0.8f * k, 1.2f * k, 0.8f * k};
  {
    pica::Gpu g;
    draw(g, p);
    put(g, 0x0C0, 0x0E0E0E0E);
    put(g, 0x0C2, 0x00010001);
    put(g, 0x0C3, 0x80808080);
    put(g, 0x0C4, 0x00000001);
    for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(filled(modulated));
    CHECK(p.programs().size() == 1 && p.shaders().size() == 1);
    // Another constant: the same program, its uniform changed.
    put(g, 0x0C3, 0xFFFFFFFF);
    go(g);
    const float whole[4] = {0.4f, 0.8f, 1, 0.8f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(whole) && p.programs().size() == 1);
    // A texture unit enabled that no stage reads: drawn as before.
    put(g, 0x080, 0x00011001);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && filled(whole) && p.programs().size() == 1);
    // Every buffer input set (TEXENV_UPDATE_BUFFER bits 8-15) where no stage reads the buffer:
    // drawn as before, with the same program.
    put(g, 0x0E0, 0xFF00);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && filled(whole) && p.programs().size() == 1);
    put(g, 0x0E0, 0);
    // Another combine on the same sources (Add, 2x: every channel past 1): another program.
    put(g, 0x0C2, 0x00020002);
    go(g);
    const float one[4] = {1, 1, 1, 1};
    CHECK(g.status().stop == pica::Stop::kNone && filled(one) && p.programs().size() == 2);
  }

  // Dot3 RGB through the pipeline (GL_DOT3_RGB,
  // https://registry.khronos.org/OpenGL-Refpages/es1.1/xhtml/glTexEnv.xml):
  // stage 0 RGB Dot3 of the quad's colour (0.2, 0.4, 0.6) and constant 00 80 80, alpha Replace of
  // the colour: 4 x ((0.2 - 0.5)(0 - 0.5) + (0.4 - 0.5)(128/255 - 0.5) + (0.6 - 0.5)(128/255 -
  // 0.5)) = 0.6 on R, G, B, alpha 0.8; then RGB 2x: 1.0.
  {
    pica::Gpu g;
    draw(g, p);
    put(g, 0x0C0, 0x000000E0);
    put(g, 0x0C1, 0);
    put(g, 0x0C2, 0x00000006);
    put(g, 0x0C3, 0x00808000);
    put(g, 0x0C4, 0);
    for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
    const uint32_t programs = p.programs().size();
    go(g);
    const float dotted[4] = {0.6f, 0.6f, 0.6f, 0.8f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(dotted));
    CHECK(p.programs().size() == programs + 1);
    put(g, 0x0C4, 0x00000001);
    go(g);
    const float doubled[4] = {1, 1, 1, 0.8f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(doubled));
  }

  // The combiner buffer through the pipeline. Stage 0 Replace of constant 0x80, stage
  // 2 Replace of the buffer, the rest passing it on: with no buffer input the quad is the buffer
  // colour (TEXENV_BUFFER_COLOR, a uniform: another colour, the same program); with TexEnv 1's
  // RGB and alpha inputs (bits 8, 12) stage 0's result, another program. Then white again, as
  // the next block expects of the quad.
  {
    pica::Gpu g;
    draw(g, p);
    put(g, 0x0C0, 0x0EEE0EEE);
    put(g, 0x0C2, 0);
    put(g, 0x0C3, 0x80808080);
    put(g, 0x0C4, 0);
    for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
    put(g, pica::texenv_reg(2), 0x0EED0EED);
    put(g, 0x0FD, 0x40C08020);
    const uint32_t programs = p.programs().size();
    go(g);
    const float b0[4] = {0x20 / 255.0f, 0x80 / 255.0f, 0xC0 / 255.0f, 0x40 / 255.0f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(b0));
    CHECK(p.programs().size() == programs + 1);
    put(g, 0x0FD, 0xFF102030);
    go(g);
    const float b1[4] = {0x30 / 255.0f, 0x20 / 255.0f, 0x10 / 255.0f, 1};
    CHECK(g.status().stop == pica::Stop::kNone && filled(b1));
    CHECK(p.programs().size() == programs + 1);
    put(g, 0x0E0, 0x1100);
    go(g);
    const float half[4] = {128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 128 / 255.0f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(half));
    CHECK(p.programs().size() == programs + 2);
    put(g, 0x0C3, 0xFFFFFFFF);
    go(g);
    const float white[4] = {1, 1, 1, 1};
    CHECK(g.status().stop == pica::Stop::kNone && filled(white));
  }

  // The indices of each draw from its own place in the index stream. After the
  // quads above, three other indices (2, 3, 0: the upper left half) draw that half only; the
  // first draw's three (0, 1, 2) would draw the lower right one.
  {
    const uint16_t half[3] = {2, 3, 0};
    memcpy(vram + (0x18010180 - pica::kVramPhysical), half, sizeof half);
    pica::Gpu g;
    draw(g, p);
    put(g, 0x0C0, 0x0EEE0EEE);
    put(g, 0x0C2, 0);
    put(g, 0x0C3, 0x00000000);
    for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
    put(g, 0x227, 0x80000180);
    put(g, 0x228, 3);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone);
    uint32_t upper_left = 0, lower_right = 0;
    glReadPixels(1, 14, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &upper_left);
    glReadPixels(14, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &lower_right);
    if (!(upper_left == 0 && lower_right == 0xFFFFFFFFu))
      printf("upper left %08x lower right %08x\n", upper_left, lower_right);
    CHECK(upper_left == 0 && lower_right == 0xFFFFFFFFu);  // drawn black; the quads' white
    // The whole quad white again, as the block below expects.
    put(g, 0x227, 0x80000100);
    put(g, 0x228, 6);
    put(g, 0x0C3, 0xFFFFFFFF);
    go(g);
    const float white[4] = {1, 1, 1, 1};
    CHECK(g.status().stop == pica::Stop::kNone && filled(white));
  }

  // A blend and the alpha test through the pipeline: the quad in constant 0x40C04020
  // (R 0x20, G 0x40, B 0xC0, A 0x40) blended source alpha, one minus source alpha on RGB, One,
  // Zero on alpha over the colour buffer the block above left (Add, 2x: every channel 1):
  // RGB = src * a + dst * (1 - a). Then the alpha test Greater than 0x80 discards the quad in
  // another colour, Greater or equal keeps it; and a blend the colour buffer read refuses stops.
  {
    pica::Gpu g;
    draw(g, p);
    put(g, 0x0C0, 0x0EEE0EEE);
    put(g, 0x0C2, 0);
    put(g, 0x0C3, 0x40C04020);
    put(g, 0x0C4, 0);
    for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
    put(g, 0x101, 0x01760000);
    go(g);
    const float a = 64 / 255.0f, src[3] = {0x20 / 255.0f, 0x40 / 255.0f, 0xC0 / 255.0f};
    float mixed[4];
    for (uint32_t k = 0; k < 3; ++k) mixed[k] = src[k] * a + 1 * (1 - a);
    mixed[3] = a;
    CHECK(g.status().stop == pica::Stop::kNone && filled(mixed));
    const uint32_t programs = p.programs().size();
    put(g, 0x101, 0x01010000);
    put(g, 0x0C3, 0x80FFFFFF);
    put(g, 0x104, 0x8061);  // greater than 0x80: the alpha 0x80 fails
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && filled(mixed));
    CHECK(p.programs().size() == programs + 1);  // the test is part of the program
    put(g, 0x104, 0x8071);  // greater or equal: kept
    go(g);
    const float white[4] = {1, 1, 1, 128 / 255.0f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(white));
    put(g, 0x104, 0x0071);  // greater or equal 0: the same program, its reference changed
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && filled(white));
    CHECK(p.programs().size() == programs + 2);
    // With the test off, its function and reference fields change nothing, bit 7 included (not
    // listed with the test on): 0x000000A0 draws as with the test off, over a quad of alpha 0x40,
    // so that a function read as Equal 0 would leave 0x40.
    put(g, 0x0C3, 0x40FFFFFF);
    put(g, 0x104, 0x0000);
    go(g);
    const float quarter[4] = {1, 1, 1, 0x40 / 255.0f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(quarter));
    put(g, 0x0C3, 0x80FFFFFF);
    put(g, 0x104, 0x00A0);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && filled(white));
    put(g, 0x112, 0);
    put(g, 0x101, 0x01760000);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP COLORBUFFER_READ (0x112) frame 0"));
  }

  // The alpha test Never: stage 0 RGB primary colour x texture 0, alpha the primary's,
  // TEXUNIT_CONFIG 0x00011401 (unit 0 and texture 3 on, its other registers never set here; a
  // unit that is off reads (0, 0, 0, 0) and stops nothing), the test on with function 0. It
  // changes no pixel: not drawn (the colour buffer keeps the constant quad drawn first), no
  // program built, no stop.
  // The same draw with the test Greater than stops at the unit; with the stencil test on, at the
  // stencil (fragment_ops() still runs); with a bit the page does not list, it is not taken as
  // Never: the draw stops at the unit, as without the test.
  {
    pica::Gpu g;
    draw(g, p);
    put(g, 0x0C0, 0x0EEE0EEE);
    put(g, 0x0C2, 0);
    put(g, 0x0C3, 0x60402010);
    for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
    go(g);
    const float drawn[4] = {0x10 / 255.0f, 0x20 / 255.0f, 0x40 / 255.0f, 0x60 / 255.0f};
    CHECK(g.status().stop == pica::Stop::kNone && filled(drawn));
    const uint32_t programs = p.programs().size();
    put(g, 0x080, 0x00011401);
    put(g, 0x0C0, 0x0EE00E30);
    put(g, 0x0C2, 0x00000001);
    put(g, 0x104, 0x0001);
    go(g);
    CHECK(g.status().stop == pica::Stop::kNone && filled(drawn));
    CHECK(p.programs().size() == programs);
    put(g, 0x104, 0x0061);
    go(g);
    CHECK(line_is(g.status(), "pica: STOP TEXUNIT_CONFIG (0x080) frame 0"));
    pica::Gpu h;
    draw(h, p);
    for (uint32_t i = 1; i < 6; ++i) put(h, pica::texenv_reg(i), 0x0FFF0FFF);
    put(h, 0x080, 0x00011401);
    put(h, 0x0C0, 0x0EE00E30);
    put(h, 0x0C2, 0x00000001);
    put(h, 0x104, 0x0001);
    put(h, 0x105, 0x00000001);
    go(h);
    CHECK(line_is(h.status(), "pica: STOP STENCIL_TEST (0x105) frame 0"));
    pica::Gpu k;
    draw(k, p);
    for (uint32_t i = 1; i < 6; ++i) put(k, pica::texenv_reg(i), 0x0FFF0FFF);
    put(k, 0x080, 0x00011401);
    put(k, 0x0C0, 0x0EE00E30);
    put(k, 0x0C2, 0x00000001);
    put(k, 0x104, 0x00010001);
    go(k);
    CHECK(line_is(k.status(), "pica: STOP TEXUNIT_CONFIG (0x080) frame 0"));
  }

  // The stops of the fragment stage, in their order: the combiner's register, a texture unit,
  // fog (gas), the colour operation, the blend, the alpha test; and an unmapped colour alpha.
  {
    const uint32_t cases[][3] = {
        {0x0C8, 0x0FF10FFF, 0},  // stage 1 reads the fragment primary colour (lighting)
        {0x0C0, 0x0EE30EE3, 1},  // stage 0 reads texture 0, texture 3 on ...
        {0x0E0, 0x00000005, 2},  // ... with fog on: the texture first
        {0x0E0, 0x00000007, 3},  // gas
        {0x100, 0x00E40000, 3},  // a logic op
        {0x101, 0x01010005, 4},  // the blend equation 5 ("appear to" be Add: not relied on)
        {0x104, 0x00010061, 5},  // the alpha test with a bit the page does not list
        {0x104, 0x000000A1, 5},  // the alpha test on with bit 7, not listed
        // With the test off only the function and reference fields (bits 4-15) may be set: bits
        // 1-3 and bit 16 still stop, as with the test on.
        {0x104, 0x0000000E, 5},  // the alpha test off with bits 1-3, not listed
        {0x104, 0x000100A0, 5},  // 0xA0 with bit 16, not listed
        {0x051, 0x1F0A0908, 6},  // the colour's alpha unmapped
    };
    const char* const want[] = {
        "pica: STOP TEXENV1_SOURCE (0x0C8) frame 0",
        "pica: STOP TEXUNIT_CONFIG (0x080) frame 0",
        "pica: STOP TEXUNIT_CONFIG (0x080) frame 0",
        "pica: STOP TEXENV_UPDATE_BUFFER (0x0E0) frame 0",
        "pica: STOP COLOR_OPERATION (0x100) frame 0",
        "pica: STOP BLEND_FUNC (0x101) frame 0",
        "pica: STOP FRAGOP_ALPHA_TEST (0x104) frame 0",
        "pica: STOP FRAGOP_ALPHA_TEST (0x104) frame 0",
        "pica: STOP FRAGOP_ALPHA_TEST (0x104) frame 0",
        "pica: STOP FRAGOP_ALPHA_TEST (0x104) frame 0",
        "pica: STOP SH_OUTMAP_O0 (0x050) frame 0"};
    for (uint32_t n = 0; n < sizeof cases / sizeof *cases; ++n) {
      pica::Gpu g;
      draw(g, p);
      for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
      if (n == 2) put(g, 0x0C0, 0x0EE30EE3);
      // A unit that is off reads (0, 0, 0, 0) and stops nothing; texture 3 on does.
      if (n == 1 || n == 2) put(g, 0x080, 0x00000401);
      put(g, cases[n][0], cases[n][1]);
      go(g);
      if (!line_is(g.status(), want[n])) printf("case %u\n", n);
      CHECK(line_is(g.status(), want[n]));
    }
  }

  // With lighting off (LIGHTING_ENABLE1 1) sources 1 and 2 are (0, 0, 0, 0), alpha included
  // (the ASSUMPTION at Combiner::zeros in combiner.h), drawn and written like any value. Stage 0
  // Replace of the constant 0xFF204080, stage 1 RGB Replace of previous, alpha previous x source
  // 1; by hand (0x80, 0x40, 0x20, 0xFF x 0 = 0). Over the plain draw of constant 0x30A0B0C0 with
  // the blend Source alpha, One minus source alpha on RGB and One, Zero on alpha (0x01760000):
  // RGB = draw x 0 + buffer x 1 = the plain colour, alpha 0. 0x1C6 with a bit the page does not
  // list still stops at stage 1.
  {
    const float plain[4] = {0xC0 / 255.0f, 0xB0 / 255.0f, 0xA0 / 255.0f, 0x30 / 255.0f};
    auto setup = [&p](pica::Gpu& g, bool off) {
      draw(g, p);
      put(g, 0x0C0, 0x0EEE0EEE);
      put(g, 0x0C2, 0);
      put(g, 0x0C3, off ? 0xFF204080 : 0x30A0B0C0);
      for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
      if (off) {
        put(g, 0x08F, 0);
        put(g, 0x1C6, 1);
        put(g, 0x0C8, 0x0E1F0E1F);
        put(g, 0x0CA, 0x00010000);
      }
    };
    const float written[4] = {0x80 / 255.0f, 0x40 / 255.0f, 0x20 / 255.0f, 0};
    const float through[4] = {plain[0], plain[1], plain[2], 0};
    for (uint32_t en0 = 0; en0 < 2; ++en0) {
      pica::Gpu g;
      setup(g, false);
      go(g);
      CHECK(g.status().stop == pica::Stop::kNone && filled(plain));
      pica::Gpu l;
      setup(l, true);
      put(l, 0x08F, en0);
      go(l);
      CHECK(l.status().stop == pica::Stop::kNone && filled(written));
      go(g);
      CHECK(g.status().stop == pica::Stop::kNone && filled(plain));
      pica::Gpu b;
      setup(b, true);
      put(b, 0x08F, en0);
      put(b, 0x101, 0x01760000);
      go(b);
      CHECK(b.status().stop == pica::Stop::kNone && filled(through));
    }
    // The alpha test Greater than 0 on the source-1 alpha: every fragment fails it (0 > 0 is
    // false), the buffer keeps the plain colour.
    {
      pica::Gpu g;
      setup(g, false);
      go(g);
      pica::Gpu t;
      setup(t, true);
      put(t, 0x104, 0x0061);
      go(t);
      CHECK(t.status().stop == pica::Stop::kNone && filled(plain));
    }
    pica::Gpu h;
    setup(h, true);
    put(h, 0x1C6, 3);
    go(h);
    CHECK(line_is(h.status(), "pica: STOP TEXENV1_SOURCE (0x0C8) frame 0"));
  }

  // A texture source of a unit that is off is (0, 0, 0, 0), alpha included, and the unit is not
  // read (the ASSUMPTION at Combiner::zeros in combiner.h). Stage 0 RGB and alpha Add(texture n,
  // constant 0x30A0B0C0) with TEXUNIT_CONFIG 0, no unit configured: the constant alone is drawn.
  // With unit 1 enabled and nothing set up for it, the draw reaches the unit and stops at its
  // registers.
  {
    const float constant[4] = {0xC0 / 255.0f, 0xB0 / 255.0f, 0xA0 / 255.0f, 0x30 / 255.0f};
    for (uint32_t src = 3; src <= 6; ++src) {
      pica::Gpu g;
      draw(g, p);
      put(g, 0x0C0, (0x0EE0 | src) << 16 | 0x0EE0 | src);
      put(g, 0x0C2, 0x00020002);
      put(g, 0x0C3, 0x30A0B0C0);
      for (uint32_t i = 1; i < 6; ++i) put(g, pica::texenv_reg(i), 0x0FFF0FFF);
      put(g, 0x080, 0);
      go(g);
      if (!(g.status().stop == pica::Stop::kNone && filled(constant))) printf("source %u\n", src);
      CHECK(g.status().stop == pica::Stop::kNone && filled(constant));
    }
    pica::Gpu e;
    draw(e, p);
    put(e, 0x0C0, 0x0EE40EE4);
    put(e, 0x0C2, 0x00020002);
    for (uint32_t i = 1; i < 6; ++i) put(e, pica::texenv_reg(i), 0x0FFF0FFF);
    put(e, 0x080, 0x2);
    go(e);
    CHECK(e.status().stop != pica::Stop::kNone);
  }

  return pass("fragment");
}
