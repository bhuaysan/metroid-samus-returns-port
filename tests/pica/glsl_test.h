// The GL side of the vertex shader tests: a translated program run by GL on vertices we give it,
// its outputs and gl_Position read back through transform feedback, and compared with the
// reference interpreter vsh_run(); and the random numbers the tests draw from a fixed seed.
#pragma once

#include <GLES3/gl32.h>
#include <math.h>

#include "vsh_test.h"
#include "vshader.h"

namespace vt {

inline uint32_t g_seed = 0x070B0001;
inline uint32_t rnd(uint32_t n) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return (g_seed >> 8) % n;
}
inline float rndf() { return (float(rnd(2001)) - 1000.0f) / 400.0f; }  // -2.5 .. 2.5

// Runs `shader` with the uniforms of `v` and the depth map (scale, offset) on `n` vertices whose
// inputs are `in[vertex][register]`, and returns each vertex's outputs pica_o0-o6 and gl_Position
// in `got[vertex][0-7]`.
inline void run_gl(GLuint shader, const pica::VshConfig& v, float scale, float offset,
                   uint32_t n, const float (*in)[16][4], float (*got)[8][4]) {
  static const char* const kFrag =
      "#version 310 es\nprecision highp float;\nout vec4 colour;\n"
      "void main() { colour = vec4(1.0); }\n";
  static const char* const kNames[8] = {"pica_o0", "pica_o1", "pica_o2", "pica_o3",
                                        "pica_o4", "pica_o5", "pica_o6", "gl_Position"};
  const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(fs, 1, &kFrag, nullptr);
  glCompileShader(fs);
  const GLuint prog = glCreateProgram();
  glAttachShader(prog, shader);
  glAttachShader(prog, fs);
  glTransformFeedbackVaryings(prog, 8, kNames, GL_INTERLEAVED_ATTRIBS);
  glLinkProgram(prog);
  GLint ok = GL_FALSE;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[1024] = "";
    glGetProgramInfoLog(prog, sizeof log, nullptr, log);
    printf("link: %s\n", log);
  }
  CHECK(ok == GL_TRUE);
  glUseProgram(prog);
  pica::Draw d = {};
  d.depth_scale = scale;
  d.depth_offset = offset;
  vshader::set_uniforms(prog, v, d);
  GLuint vao, bufs[2];
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(2, bufs);
  glBindBuffer(GL_ARRAY_BUFFER, bufs[0]);
  glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(n * sizeof *in), in, GL_STATIC_DRAW);
  for (GLuint reg = 0; reg < 16; ++reg) {
    glVertexAttribPointer(reg, 4, GL_FLOAT, GL_FALSE, sizeof *in,
                          reinterpret_cast<const void*>(uintptr_t(reg * 16)));
    glEnableVertexAttribArray(reg);
  }
  glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, bufs[1]);
  glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, GLsizeiptr(n * sizeof *got), nullptr,
               GL_STATIC_READ);
  glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, bufs[1]);
  // A draw needs a complete framebuffer even when nothing is rasterized: a 1x1 one.
  GLuint fbo, rb;
  glGenFramebuffers(1, &fbo);
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  glEnable(GL_RASTERIZER_DISCARD);
  glBeginTransformFeedback(GL_POINTS);
  glDrawArrays(GL_POINTS, 0, GLsizei(n));
  glEndTransformFeedback();
  glDisable(GL_RASTERIZER_DISCARD);
  const void* p = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, GLsizeiptr(n * sizeof *got),
                                   GL_MAP_READ_BIT);
  CHECK(p != nullptr);
  memcpy(got, p, n * sizeof *got);
  glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
  CHECK(glGetError() == GL_NO_ERROR);
  glDeleteFramebuffers(1, &fbo);
  glDeleteRenderbuffers(1, &rb);
  glDeleteBuffers(2, bufs);
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(prog);
  glDeleteShader(fs);
}

// GL's value equals the interpreter's: both NaN, the same infinity, or within 1e-4 relative.
inline bool same(float got, float want) {
  if (isnan(want)) return isnan(got);
  if (isinf(want)) return got == want;
  return fabsf(got - want) <= 1e-4f * (1.0f + fabsf(want));
}

// The interpreter's outputs of `n` vertices, mapped as GL writes them: output k = o(out_reg[k]),
// gl_Position = the position components with the depth map applied (vsh.cpp).
// True when GL's `got` matches them; else prints the first difference.
inline bool matches(const pica::Gpu& g, const pica::VshConfig& v, float scale, float offset,
                    uint32_t n, const float (*in)[16][4], const float (*got)[8][4]) {
  for (uint32_t i = 0; i < n; ++i) {
    float o[16][4];
    CHECK(pica::vsh_run(g, v, in[i], o) == pica::kNumRegs);
    float want[8][4] = {};
    for (uint32_t k = 0; k < v.outputs; ++k) memcpy(want[k], o[v.out_reg[k]], 16);
    float p[4];
    for (uint32_t c = 0; c < 4; ++c) p[c] = want[v.position[c] / 4][v.position[c] % 4];
    const float pos[4] = {p[0], p[1], 2 * scale * p[2] + (2 * offset - 1) * p[3], p[3]};
    memcpy(want[7], pos, 16);
    for (uint32_t k = 0; k < 8; ++k) {
      if (k < 7 && k >= v.outputs) continue;
      for (uint32_t c = 0; c < 4; ++c)
        if (!same(got[i][k][c], want[k][c])) {
          printf("vertex %u output %u.%u: GL %.9g, interpreter %.9g\n", i, k, c, got[i][k][c],
                 want[k][c]);
          return false;
        }
    }
  }
  return true;
}

}  // namespace vt
