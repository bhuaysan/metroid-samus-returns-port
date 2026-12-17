// A small headless GL canvas for the fragment shader tests: a 240x320 RGBA8 target, a quad in
// input register v0 with its colour in v1, drawing a fshader::Program with the vertex and
// fragment uniforms set, plain or instanced through the uniform block of vshader.h.
#pragma once

#include <GLES3/gl32.h>
#include <stdlib.h>
#include <string.h>

#include "combiner.h"
#include "fshader.h"
#include "vshader.h"

namespace ft {

constexpr uint32_t kW = 240, kH = 320;

struct Canvas {
  GLuint fbo = 0, colour = 0, tag = 0, vao = 0, vbo = 0, ubo = 0;

  bool open() {
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    auto texture = [](GLuint* t) {
      glGenTextures(1, t);
      glBindTexture(GL_TEXTURE_2D, *t);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kW, kH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    };
    texture(&colour);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    texture(&tag);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, tag, 0);
    const GLenum buffers[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, buffers);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    const float x0 = -1.0f + 4.25f / 120.0f, x1 = -1.0f + 12.25f / 120.0f;
    const float y0 = -1.0f + 4.25f / 160.0f, y1 = -1.0f + 12.25f / 160.0f;
    const float q[4][8] = {
        {x0, y0, -0.5f, 1, 1, 0, 0, 1},
        {x1, y0, -0.5f, 1, 1, 0, 0, 1},
        {x1, y1, -0.5f, 1, 1, 0, 0, 1},
        {x0, y1, -0.5f, 1, 1, 0, 0, 1},
    };
    float vertices[6][8];
    memcpy(vertices[0], q[0], sizeof q[0]);
    memcpy(vertices[1], q[1], sizeof q[0]);
    memcpy(vertices[2], q[2], sizeof q[0]);
    memcpy(vertices[3], q[0], sizeof q[0]);
    memcpy(vertices[4], q[2], sizeof q[0]);
    memcpy(vertices[5], q[3], sizeof q[0]);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(float) * 8,
                          reinterpret_cast<const void*>(0));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(float) * 8,
                          reinterpret_cast<const void*>(16));
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);
    glGenBuffers(1, &ubo);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return complete && glGetError() == GL_NO_ERROR;
  }

  ~Canvas() {
    if (ubo != 0) glDeleteBuffers(1, &ubo);
    if (vbo != 0) glDeleteBuffers(1, &vbo);
    if (vao != 0) glDeleteVertexArrays(1, &vao);
    if (tag != 0) glDeleteTextures(1, &tag);
    if (colour != 0) glDeleteTextures(1, &colour);
    if (fbo != 0) glDeleteFramebuffers(1, &fbo);
  }

  void clear() {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, GLsizei(kW), GLsizei(kH));
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
  }

  uint8_t* read() const {
    uint8_t* px = static_cast<uint8_t*>(malloc(size_t(kW) * kH * 4));
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, GLsizei(kW), GLsizei(kH), GL_RGBA, GL_UNSIGNED_BYTE, px);
    return px;
  }

  static void bind(const fshader::Program& p, const pica::VshConfig& v, const pica::Combiner& c,
                   const pica::Draw& d) {
    if (p.linked != 0) {
      glBindProgramPipeline(0);
      glUseProgram(p.linked);
      vshader::set_uniforms(p.linked, v, d);
      fshader::set_uniforms(p.linked, c);
    } else {
      glUseProgram(p.vertex);
      vshader::set_uniforms(p.vertex, v, d);
      glUseProgram(p.fragment);
      fshader::set_uniforms(p.fragment, c);
      glUseProgram(0);
      glBindProgramPipeline(p.pipeline);
    }
  }

  bool draw(const fshader::Program& p, const pica::VshConfig& v, const pica::Combiner& c,
            const pica::Draw& d) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glBindVertexArray(vao);
    bind(p, v, c, d);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindProgramPipeline(0);
    glUseProgram(0);
    glBindVertexArray(0);
    return glGetError() == GL_NO_ERROR;
  }

  bool draw_instanced(const fshader::Program& p, const pica::VshConfig& v, const pica::Combiner& c,
                      const pica::Draw& d, const float* block, uint32_t block_instances,
                      uint32_t count) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    glBufferData(GL_UNIFORM_BUFFER,
                 GLsizeiptr(size_t(block_instances) * pica::kFloatUniforms * 16), block,
                 GL_STREAM_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, vshader::kInstanceBinding, ubo);
    bind(p, v, c, d);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, GLsizei(count));
    glBindProgramPipeline(0);
    glUseProgram(0);
    glBindVertexArray(0);
    glBindBufferBase(GL_UNIFORM_BUFFER, vshader::kInstanceBinding, 0);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    return glGetError() == GL_NO_ERROR;
  }
};

}  // namespace ft
