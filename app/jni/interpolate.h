// Top-screen interpolation in screen texture coordinates. Only the history copy and the
// small motion field survive a swap. No guest memory, readback or change to the replay clock.
#pragma once

#include <GLES3/gl32.h>

#include "blit.h"
#include "glcompat.h"

namespace interpolate {

// Find a displacement centred on each block. Test both directions along each axis, refining
// from large steps to a single texel. Keep zero on ties, especially for stationary text.
// Store signed eighths of a texel biased by 128 in RG and the match error in B (RGBA8).
constexpr const char* kSearch = R"(#version 300 es
precision highp float;
uniform highp sampler2D beforeImage;
uniform highp sampler2D afterImage;
in vec2 tc;
out vec4 colour;
float difference(vec2 a, vec2 b) {
  vec3 d = abs(texture(beforeImage, a).rgb - texture(afterImage, b).rgb);
  return dot(d, vec3(0.25, 0.5, 0.25));
}
float cost(vec2 centre, vec2 stepSize, vec2 v) {
  vec2 a = centre - v * stepSize * 0.5;
  vec2 b = centre + v * stepSize * 0.5;
  vec2 x = stepSize * 3.0;
  vec2 y = vec2(x.x, -x.y);
  return (difference(a,b) + difference(a+x,b+x) + difference(a-x,b-x)
          + difference(a+y,b+y) + difference(a-y,b-y)) * 0.2;
}
void main() {
  vec2 texel = 1.0 / vec2(textureSize(afterImage, 0));
  vec2 margin = min(texel * 12.0, vec2(0.5));
  vec2 centre = clamp(tc.yx, margin, 1.0 - margin);
  vec2 best = vec2(0.0);
  float error = cost(centre, texel, best);
  for (int scale = 8; scale >= 1; scale /= 2) {
    vec2 origin = best;
    vec2 axis = vec2(float(scale), 0.0);
    for (int i = 0; i < 2; ++i) {
      float left = cost(centre, texel, origin - axis);
      float right = cost(centre, texel, origin + axis);
      if (min(left, right) + 0.001 < error) {
        best = left < right ? origin - axis : origin + axis;
        error = min(left, right);
      }
      axis = axis.yx;
    }
  }
  colour = vec4((best * 8.0 + 128.0) / 255.0, error, 1.0);
}
)";

// Sample both endpoints halfway along the motion. Reject poor matches at block and pixel
// level: on cuts or newly exposed edges hold the old pixel instead of dissolving it.
constexpr const char* kMiddle = R"(#version 300 es
precision highp float;
uniform highp sampler2D beforeImage;
uniform highp sampler2D afterImage;
uniform highp sampler2D motion;
uniform int sharp;
in vec2 tc;
out vec4 colour;
void main() {
  vec3 field = texture(motion, tc).rgb;
  vec2 size = vec2(textureSize(afterImage, 0));
  vec2 halfStep = (field.rg * 255.0 - 128.0) / (16.0 * size);
  // Match the nearest blit on upscales so that stationary details do not pulse.
  vec2 centre = sharp == 1 ? (floor(tc * size) + 0.5) / size : tc;
  vec3 a = texture(beforeImage, centre - halfStep).rgb;
  vec3 b = texture(afterImage, centre + halfStep).rgb;
  vec3 old = texture(beforeImage, centre).rgb;
  vec3 d = abs(a - b);
  float error = max(field.b, max(d.r, max(d.g, d.b)));
  colour = vec4(mix((a+b)*0.5, old, smoothstep(0.04, 0.16, error)), 1.0);
}
)";

struct History {
  GLuint search = 0, middle = 0, previous = 0, field = 0, framebuffer = 0, linear = 0;
  int width = 0, height = 0, cols = 0, rows = 0;
  uint32_t frame = 0;
  bool valid = false;

  bool init(GLuint (*compile)(GLenum, const char*)) {
    auto link = [&](const char* fragment) {
      GLuint program = glCreateProgram();
      GLuint vs = compile(GL_VERTEX_SHADER, blit::kVertex);
      GLuint fs = compile(GL_FRAGMENT_SHADER, fragment);
      glAttachShader(program, vs);
      glAttachShader(program, fs);
      glLinkProgram(program);
      glDeleteShader(vs);
      glDeleteShader(fs);
      GLint ok = 0;
      glGetProgramiv(program, GL_LINK_STATUS, &ok);
      if (!ok) return GLuint(0);
      glUseProgram(program);
      glUniform1i(glGetUniformLocation(program, "beforeImage"), 0);
      glUniform1i(glGetUniformLocation(program, "afterImage"), 1);
      return program;
    };
    search = link(kSearch);
    middle = link(kMiddle);
    if (!search || !middle) return false;
    glUniform1i(glGetUniformLocation(middle, "motion"), 2);
    glGenTextures(1, &previous);
    glGenTextures(1, &field);
    glGenFramebuffers(1, &framebuffer);
    glGenSamplers(1, &linear);
    glSamplerParameteri(linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(linear, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(linear, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return glGetError() == GL_NO_ERROR;
  }

  // Force first-use pipeline creation before the guest starts. Both targets are RGBA8,
  // like the real passes. Use temporary storage independent of the two screen textures.
  bool warm(GLuint vao) {
    GLuint texture, target;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const uint32_t black = 0;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &black);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    if (!remember(texture, 0, 1, 1)) return false;
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glBindVertexArray(vao);
    draw(previous, target, 0, 0, 1, 1);
    glFinish();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &target);
    glDeleteTextures(1, &texture);
    valid = false;
    return glGetError() == GL_NO_ERROR;
  }

  bool pair(uint32_t next, int w, int h) const {
    return valid && next - frame == 2 && w == width && h == height;
  }

  bool remember(GLuint image, uint32_t next, int w, int h) {
    if (w != width || h != height) {
      width = w, height = h;
      cols = (w + 11) / 12, rows = (h + 11) / 12;
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, previous);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glBindTexture(GL_TEXTURE_2D, field);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, field, 0);
      const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glBindTexture(GL_TEXTURE_2D, 0);
      if (status != GL_FRAMEBUFFER_COMPLETE) return false;
    }
    glcompat::copy_image_sub_data(image, GL_TEXTURE_2D, 0, 0, 0, 0, previous, GL_TEXTURE_2D,
                                  0, 0, 0, 0, w, h, 1);
    frame = next;
    valid = glGetError() == GL_NO_ERROR;
    return valid;
  }

  // With the blit's VAO and fixed-function state. Leave the regular blit a clean set of units.
  void draw(GLuint image, GLuint target, int x, int y, int w, int h) const {
    for (int i = 0; i < 2; ++i) {
      glActiveTexture(GL_TEXTURE0 + i);
      glBindTexture(GL_TEXTURE_2D, i == 0 ? previous : image);
      glBindSampler(i, linear);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, cols, rows);
    glUseProgram(search);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(x, y, w, h);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, field);
    glBindSampler(2, linear);
    glUseProgram(middle);
    glUniform1i(glGetUniformLocation(middle, "sharp"), w > height || h > width);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    for (int i = 2; i >= 0; --i) {
      glActiveTexture(GL_TEXTURE0 + i);
      glBindTexture(GL_TEXTURE_2D, 0);
      glBindSampler(i, 0);
    }
  }
};

}  // namespace interpolate
