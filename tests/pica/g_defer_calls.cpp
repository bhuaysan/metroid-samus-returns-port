// calls::Log (runtime/pica/replay/calls.h): each of its GL calls, listed and made by run(),
// leaves GL in the state the same call made at once leaves it in. Every call is made once by a
// Log that is off and once by one that is on, from the same start, and the state GL reports after
// each (glGet*, the uniforms' values, a draw's pixels) must be equal, must differ from the start
// (the call did something), and must be the start's while the call is only listed.
#include <GLES3/gl32.h>
#include <stdlib.h>
#include <string.h>

#include "calls.h"
#include "egl.h"
#include "pica_test.h"

namespace {

GLuint program, sampler, texture[2], buffer[2], pipe, vao, fbo, colour;
GLint loc4, loci, loc2, loc1, locf;

GLuint shader(GLenum type, const char* text) {
  const GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &text, nullptr);
  glCompileShader(s);
  GLint ok = GL_FALSE;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[512] = "";
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    printf("shader: %s\n", log);
  }
  CHECK(ok == GL_TRUE);
  return s;
}

// Every uniform kind of calls::Log::Uniform, each used so that it stays active; the instance
// moves the quad half a clip unit to the right (the instanced draw's count shows in the pixels).
void make_objects() {
  const GLuint vs = shader(GL_VERTEX_SHADER,
                           "#version 320 es\n"
                           "in vec2 pos;\n"
                           "void main() {\n"
                           "  gl_Position = vec4(pos.x + 0.5 * float(gl_InstanceID), pos.y, 0.0, 1.0);\n"
                           "}\n");
  const GLuint fs = shader(GL_FRAGMENT_SHADER,
                           "#version 320 es\n"
                           "precision highp float;\n"
                           "uniform vec4 u4[2];\n"
                           "uniform int ui;\n"
                           "uniform vec2 u2;\n"
                           "uniform float u1;\n"
                           "uniform float uf[3];\n"
                           "out vec4 c;\n"
                           "void main() {\n"
                           "  c = vec4(u4[0].x + u4[1].w, float(ui) * 0.125 + u2.y, u1 + uf[2], 1.0);\n"
                           "}\n");
  program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glBindAttribLocation(program, 0, "pos");
  glLinkProgram(program);
  GLint ok = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  CHECK(ok == GL_TRUE);
  loc4 = glGetUniformLocation(program, "u4");
  loci = glGetUniformLocation(program, "ui");
  loc2 = glGetUniformLocation(program, "u2");
  loc1 = glGetUniformLocation(program, "u1");
  locf = glGetUniformLocation(program, "uf");
  CHECK(loc4 >= 0 && loci >= 0 && loc2 >= 0 && loc1 >= 0 && locf >= 0);
  glGenSamplers(1, &sampler);
  glGenTextures(2, texture);
  for (GLuint t : texture) {
    glBindTexture(GL_TEXTURE_2D, t);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  glGenProgramPipelines(1, &pipe);
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(2, buffer);
  // buffer[0]: a quad over clip x [-1, -0.5], y [-1, 1]; buffer[1]: its indices.
  const float quad[8] = {-1, -1, -0.5f, -1, -0.5f, 1, -1, 1};
  const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
  glBindBuffer(GL_ARRAY_BUFFER, buffer[0]);
  glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer[1]);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof index, index, GL_STATIC_DRAW);
  glBindBuffer(GL_UNIFORM_BUFFER, buffer[0]);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_UNIFORM_BUFFER, 0);
  // A 4x1 colour buffer: one pixel per half clip unit, so n instances colour n pixels.
  glGenTextures(1, &colour);
  glBindTexture(GL_TEXTURE_2D, colour);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
  CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  CHECK(glGetError() == GL_NO_ERROR);
}

// The same start before every call: GL's defaults where a call changes them, the uniforms 0,
// the colour buffer cleared.
void reset() {
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glViewport(0, 0, 4, 1);
  glFrontFace(GL_CCW);
  glCullFace(GL_BACK);
  glDepthFunc(GL_LESS);
  glDepthMask(GL_TRUE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ZERO);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  glBlendColor(0, 0, 0, 0);
  glUseProgram(0);
  glBindProgramPipeline(0);
  const float zero[8] = {};
  glProgramUniform4fv(program, loc4, 2, zero);
  glProgramUniform1i(program, loci, 0);
  glProgramUniform2f(program, loc2, 0, 0);
  glProgramUniform1f(program, loc1, 0);
  glProgramUniform1fv(program, locf, 3, zero);
  for (GLuint unit = 0; unit < 2; ++unit) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindSampler(unit, 0);
  }
  glActiveTexture(GL_TEXTURE0);
  glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_LINEAR);
  glSamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, -1000);
  glSamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR, zero);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBufferBase(GL_UNIFORM_BUFFER, 2, 0);
  glBindBuffer(GL_UNIFORM_BUFFER, 0);
  glVertexAttrib4f(3, 0, 0, 0, 1);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
  glDisableVertexAttribArray(2);
  glDisableVertexAttribArray(0);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  CHECK(glGetError() == GL_NO_ERROR);
}

// What GL reports of everything the calls set; reading the units' state moves the active unit
// and puts it back.
struct State {
  GLint i[64];
  GLfloat f[40];
  GLboolean b[16];
  uint8_t px[16];
};

State snap() {
  State s;
  memset(&s, 0, sizeof s);
  GLint* i = s.i;
  GLfloat* f = s.f;
  GLboolean* b = s.b;
  *b++ = glIsEnabled(GL_CULL_FACE);
  *b++ = glIsEnabled(GL_DEPTH_TEST);
  *b++ = glIsEnabled(GL_BLEND);
  *b++ = glIsEnabledi(GL_BLEND, 1);
  glGetBooleanv(GL_DEPTH_WRITEMASK, b++);
  glGetBooleanv(GL_COLOR_WRITEMASK, b), b += 4;
  glGetBooleani_v(GL_COLOR_WRITEMASK, 1, b), b += 4;
  glGetIntegerv(GL_VIEWPORT, i), i += 4;
  const GLenum ints[] = {GL_FRONT_FACE, GL_CULL_FACE_MODE, GL_DEPTH_FUNC, GL_BLEND_SRC_RGB,
                         GL_BLEND_DST_RGB, GL_BLEND_SRC_ALPHA, GL_BLEND_DST_ALPHA,
                         GL_BLEND_EQUATION_RGB, GL_BLEND_EQUATION_ALPHA, GL_CURRENT_PROGRAM,
                         GL_PROGRAM_PIPELINE_BINDING, GL_ACTIVE_TEXTURE, GL_ARRAY_BUFFER_BINDING,
                         GL_UNIFORM_BUFFER_BINDING};
  for (GLenum e : ints) glGetIntegerv(e, i++);
  glGetFloatv(GL_BLEND_COLOR, f), f += 4;
  GLint active = 0;
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
  for (GLuint unit = 0; unit < 2; ++unit) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, i++);
    glGetIntegerv(GL_SAMPLER_BINDING, i++);
  }
  glActiveTexture(GLenum(active));
  glGetSamplerParameteriv(sampler, GL_TEXTURE_MIN_FILTER, i++);
  glGetSamplerParameterfv(sampler, GL_TEXTURE_MIN_LOD, f++);
  glGetSamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR, f), f += 4;
  glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 2, i++);
  GLint64 range[2] = {};
  glGetInteger64i_v(GL_UNIFORM_BUFFER_START, 2, &range[0]);
  glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, 2, &range[1]);
  *i++ = GLint(range[0]), *i++ = GLint(range[1]);
  glGetVertexAttribfv(3, GL_CURRENT_VERTEX_ATTRIB, f), f += 4;
  glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_SIZE, i++);
  glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_TYPE, i++);
  glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_STRIDE, i++);
  glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, i++);
  glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED, i++);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, i++);
  void* at = nullptr;
  glGetVertexAttribPointerv(2, GL_VERTEX_ATTRIB_ARRAY_POINTER, &at);
  *i++ = GLint(uintptr_t(at));
  for (GLint k = 0; k < 2; ++k) glGetUniformfv(program, loc4 + k, f), f += 4;
  glGetUniformiv(program, loci, i++);
  glGetUniformfv(program, loc2, f), f += 2;
  glGetUniformfv(program, loc1, f++);
  for (GLint k = 0; k < 3; ++k) glGetUniformfv(program, locf + k, f++);
  glReadPixels(0, 0, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, s.px);
  CHECK(glGetError() == GL_NO_ERROR);
  return s;
}

bool same(const State& a, const State& b) { return memcmp(&a, &b, sizeof a) == 0; }

// A draw's setup made at once: the program, its uniforms, the quad's array and indices.
void draw_setup() {
  glUseProgram(program);
  const float red[8] = {0.5f, 0, 0, 0, 0, 0, 0, 0.25f};  // R = u4[0].x + u4[1].w = 0.75
  glProgramUniform4fv(program, loc4, 2, red);
  glBindBuffer(GL_ARRAY_BUFFER, buffer[0]);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glEnableVertexAttribArray(0);
}

struct Case {
  const char* name;
  void (*call)(calls::Log&);
  bool draw;  // draw_setup() first
};

const float kFour[4] = {0.25f, 0.5f, 0.75f, 1.0f};
const float kAttrib[4] = {0.25f, 0.5f, 0.75f, 2.0f};  // w not GL's default 1
const float kEight[8] = {1, 2, 3, 4, 5, 6, 7, 8};
const float kThree[3] = {0.5f, 1.5f, 2.5f};
const GLint kSeven = 7;
const float kTwo[2] = {3.5f, 4.5f};
const float kOne = 9.25f;
const float kBorder[4] = {0.25f, 0.5f, 0.75f, 1.0f};

const Case kCases[] = {
    {"enable", [](calls::Log& l) { l.enable(GL_CULL_FACE); }, false},
    {"disable", [](calls::Log& l) { l.enable(GL_BLEND), l.disable(GL_BLEND), l.enable(GL_DEPTH_TEST); }, false},
    {"enablei", [](calls::Log& l) { l.enable(GL_BLEND), l.disablei(GL_BLEND, 1); }, false},
    {"disablei", [](calls::Log& l) { l.enablei(GL_BLEND, 1); }, false},
    {"viewport", [](calls::Log& l) { l.viewport(1, 2, 30, 40); }, false},
    {"front_face", [](calls::Log& l) { l.front_face(GL_CW); }, false},
    {"cull_face", [](calls::Log& l) { l.cull_face(GL_FRONT_AND_BACK); }, false},
    {"depth_func", [](calls::Log& l) { l.depth_func(GL_GEQUAL); }, false},
    {"depth_mask", [](calls::Log& l) { l.depth_mask(false); }, false},
    {"colour_mask", [](calls::Log& l) { l.colour_mask(true, false, true, false); }, false},
    {"colour_maski", [](calls::Log& l) { l.colour_maski(1, false, true, false, false); }, false},
    {"blend_func_separate",
     [](calls::Log& l) { l.blend_func_separate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_COLOR, GL_ONE); },
     false},
    {"blend_equation_separate", [](calls::Log& l) { l.blend_equation_separate(GL_FUNC_SUBTRACT, GL_MAX); }, false},
    {"blend_colour", [](calls::Log& l) { l.blend_colour(kFour); }, false},
    {"use_program", [](calls::Log& l) { l.use_program(program); }, false},
    {"bind_program_pipeline", [](calls::Log& l) { l.bind_program_pipeline(pipe); }, false},
    {"uniform vec4[2]",
     [](calls::Log& l) { l.program_uniform(calls::Log::kVec4, program, loc4, 2, kEight, 8); }, false},
    {"uniform int", [](calls::Log& l) { l.program_uniform(calls::Log::kInt, program, loci, 1, &kSeven, 1); },
     false},
    {"uniform vec2", [](calls::Log& l) { l.program_uniform(calls::Log::kVec2, program, loc2, 1, kTwo, 2); },
     false},
    {"uniform float", [](calls::Log& l) { l.program_uniform(calls::Log::kFloat, program, loc1, 1, &kOne, 1); },
     false},
    {"uniform float[3]",
     [](calls::Log& l) { l.program_uniform(calls::Log::kFloats, program, locf, 3, kThree, 3); }, false},
    {"active_texture", [](calls::Log& l) { l.active_texture(GL_TEXTURE1); }, false},
    {"bind_texture", [](calls::Log& l) {
       l.active_texture(GL_TEXTURE1), l.bind_texture(GL_TEXTURE_2D, texture[1]);
       l.active_texture(GL_TEXTURE0), l.bind_texture(GL_TEXTURE_2D, texture[0]);
     }, false},
    {"bind_sampler", [](calls::Log& l) { l.bind_sampler(1, sampler); }, false},
    {"sampler_parameteri", [](calls::Log& l) { l.sampler_parameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR); },
     false},
    {"sampler_parameterf", [](calls::Log& l) { l.sampler_parameterf(sampler, GL_TEXTURE_MIN_LOD, 2.5f); },
     false},
    {"sampler_parameterfv",
     [](calls::Log& l) { l.sampler_parameterfv(sampler, GL_TEXTURE_BORDER_COLOR, kBorder); },
     false},
    {"bind_buffer", [](calls::Log& l) { l.bind_buffer(GL_ARRAY_BUFFER, buffer[0]); }, false},
    {"bind_buffer_range",
     [](calls::Log& l) { l.bind_buffer_range(GL_UNIFORM_BUFFER, 2, buffer[1], 0, 8); }, false},
    {"vertex_attrib4fv", [](calls::Log& l) { l.vertex_attrib4fv(3, kAttrib); }, false},
    {"vertex_attrib_pointer", [](calls::Log& l) {
       l.bind_buffer(GL_ARRAY_BUFFER, buffer[0]);
       l.vertex_attrib_pointer(2, 3, GL_UNSIGNED_BYTE, 12, 4);
     }, false},
    {"enable_vertex_attrib_array", [](calls::Log& l) { l.enable_vertex_attrib_array(2); }, false},
    {"disable_vertex_attrib_array",
     [](calls::Log& l) { l.enable_vertex_attrib_array(2), l.disable_vertex_attrib_array(2), l.enable_vertex_attrib_array(0); },
     false},
    {"draw_range_elements",
     [](calls::Log& l) { l.draw_range_elements(GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, 0); }, true},
    {"draw_elements_instanced",
     [](calls::Log& l) { l.draw_elements_instanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0, 3); }, true},
};

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  make_objects();
  for (const Case& c : kCases) {
    reset();
    if (c.draw) draw_setup();
    const State start = snap();
    calls::Log off;
    c.call(off);
    const State made = snap();
    CHECK(off.empty() && off.draws() == 0);
    reset();
    if (c.draw) draw_setup();
    calls::Log on;
    on.set_on(true);
    c.call(on);
    const State listed = snap();
    const uint32_t draws = on.run();
    const State run = snap();
    const bool ok = !same(start, made) && same(start, listed) && same(made, run) && on.empty() &&
                    draws == (c.draw ? 1u : 0u);
    printf("%s: %s\n", c.name, ok ? "same" : "DIFFERENT");
    CHECK(!same(start, made));   // the call changed something GL reports
    CHECK(same(start, listed));  // listed: nothing made yet
    CHECK(same(made, run));      // run(): what the call made at once
    CHECK(on.empty() && draws == (c.draw ? 1u : 0u));
  }
  printf("PASS defer_calls\n");
  return 0;
}
