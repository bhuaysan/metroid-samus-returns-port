// The context's own state: errors, capabilities, fixed-function values and what glGet* reads.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "state.h"

#ifndef VKGL_BUILD
#define VKGL_BUILD "host"
#endif

namespace vkgl {

Objects objects;
thread_local Context* t_context = nullptr;

namespace {

int cap_of(GLenum cap) {
  switch (cap) {
    case GL_BLEND: return kCapBlend;
    case GL_CULL_FACE: return kCapCull;
    case GL_DEPTH_TEST: return kCapDepth;
    case GL_STENCIL_TEST: return kCapStencil;
    case GL_SCISSOR_TEST: return kCapScissor;
    case GL_RASTERIZER_DISCARD: return kCapDiscard;
    case GL_DITHER: return kCapDither;
    case GL_POLYGON_OFFSET_FILL: return kCapPolygonOffset;
    case GL_SAMPLE_ALPHA_TO_COVERAGE: return kCapCoverage;
    default: return -1;
  }
}

void set_cap(Context& ctx, GLenum cap, bool on) {
  const int c = cap_of(cap);
  if (c < 0) {
    if (cap == GL_PRIMITIVE_RESTART_FIXED_INDEX || cap == GL_SAMPLE_COVERAGE ||
        cap == GL_SAMPLE_MASK)
      stop("glEnable", "capability 0x%x", cap);
    ctx.set_error(GL_INVALID_ENUM);
    return;
  }
  ctx.cap[c] = on;
  if (c == kCapBlend)
    for (bool& b : ctx.blend_on) b = on;
}

bool blend_factor(GLenum f) {
  return f == GL_ZERO || f == GL_ONE || (f >= GL_SRC_COLOR && f <= GL_SRC_ALPHA_SATURATE) ||
         (f >= GL_CONSTANT_COLOR && f <= GL_ONE_MINUS_CONSTANT_ALPHA);
}
bool blend_eq(GLenum e) {
  return e == GL_FUNC_ADD || e == GL_FUNC_SUBTRACT || e == GL_FUNC_REVERSE_SUBTRACT ||
         e == GL_MIN || e == GL_MAX;
}

// The values glGet* reads, as doubles (every one fits); the number of them.
int get(Context& ctx, GLenum pname, double* v) {
  const auto one = [v](double x) { return v[0] = x, 1; };
  const auto four = [v](const auto* a) {
    for (int i = 0; i < 4; ++i) v[i] = double(a[i]);
    return 4;
  };
  const int c = cap_of(pname);
  if (c >= 0) return one(ctx.cap[c]);
  switch (pname) {
    case GL_ACTIVE_TEXTURE: return one(GL_TEXTURE0 + ctx.active_unit);
    case GL_ARRAY_BUFFER_BINDING: return one(ctx.array_buffer);
    case GL_ELEMENT_ARRAY_BUFFER_BINDING: return one(vertex_array(ctx).elements);
    case GL_UNIFORM_BUFFER_BINDING: return one(ctx.uniform_buffer);
    case GL_TRANSFORM_FEEDBACK_BUFFER_BINDING: return one(ctx.tf_buffer);
    case GL_PIXEL_UNPACK_BUFFER_BINDING: return one(ctx.unpack_buffer);
    case GL_BLEND_COLOR: return four(ctx.blend_colour);
    case GL_BLEND_SRC_RGB: return one(ctx.blend.src_rgb);
    case GL_BLEND_DST_RGB: return one(ctx.blend.dst_rgb);
    case GL_BLEND_SRC_ALPHA: return one(ctx.blend.src_a);
    case GL_BLEND_DST_ALPHA: return one(ctx.blend.dst_a);
    case GL_BLEND_EQUATION_RGB: return one(ctx.blend.eq_rgb);
    case GL_BLEND_EQUATION_ALPHA: return one(ctx.blend.eq_a);
    case GL_COLOR_WRITEMASK: return four(ctx.mask[0]);
    case GL_CULL_FACE_MODE: return one(ctx.cull_face);
    case GL_FRONT_FACE: return one(ctx.front_face);
    case GL_CURRENT_PROGRAM: return one(ctx.program);
    case GL_PROGRAM_PIPELINE_BINDING: return one(ctx.pipeline);
    case GL_DEPTH_FUNC: return one(ctx.depth_func);
    case GL_DEPTH_WRITEMASK: return one(ctx.depth_mask);
    case GL_STENCIL_WRITEMASK: return one(double(int32_t(ctx.stencil_mask)));
    case GL_DRAW_FRAMEBUFFER_BINDING: return one(ctx.draw_fbo);
    case GL_READ_FRAMEBUFFER_BINDING: return one(ctx.read_fbo);
    case GL_RENDERBUFFER_BINDING: return one(ctx.renderbuffer);
    case GL_GPU_DISJOINT_EXT: return one(0);  // a queue's timestamps have no such event
    case GL_MAJOR_VERSION: return one(3);
    case GL_MINOR_VERSION: return one(2);
    case GL_MAX_UNIFORM_BLOCK_SIZE:
      return one(dev.props.limits.maxUniformBufferRange < kUniformRange
                     ? dev.props.limits.maxUniformBufferRange
                     : double(kUniformRange));
    case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT:
      return one(double(dev.props.limits.minUniformBufferOffsetAlignment));
    case GL_MAX_TEXTURE_SIZE: return one(dev.props.limits.maxImageDimension2D);
    case GL_NUM_PROGRAM_BINARY_FORMATS: return one(1);
    case GL_SAMPLER_BINDING: return one(ctx.sampler[ctx.active_unit]);
    case GL_TEXTURE_BINDING_2D: return one(ctx.texture[ctx.active_unit]);
    case GL_VERTEX_ARRAY_BINDING: return one(ctx.vao);
    case GL_VIEWPORT: return four(ctx.viewport);
    case GL_SCISSOR_BOX: return four(ctx.scissor);
    case GL_PACK_ALIGNMENT: return one(ctx.pack.alignment);
    case GL_UNPACK_ALIGNMENT: return one(ctx.unpack.alignment);
    case GL_UNPACK_ROW_LENGTH: return one(ctx.unpack.row_length);
    case GL_UNPACK_SKIP_ROWS: return one(ctx.unpack.skip_rows);
    case GL_UNPACK_SKIP_PIXELS: return one(ctx.unpack.skip_pixels);
    default: stop("glGet", "0x%x", pname);
  }
}

}  // namespace
}  // namespace vkgl

using namespace vkgl;

GLenum glGetError() {
  VKGL_CTX();
  const GLenum e = ctx.error;
  ctx.error = GL_NO_ERROR;
  return e;
}

void glEnable(GLenum cap) {
  VKGL_CTX();
  set_cap(ctx, cap, true);
}
void glDisable(GLenum cap) {
  VKGL_CTX();
  set_cap(ctx, cap, false);
}
void glEnablei(GLenum cap, GLuint index) {
  VKGL_CTX();
  if (cap != GL_BLEND || index >= kColours) stop("glEnablei", "0x%x index %u", cap, index);
  ctx.blend_on[index] = true;
}
void glDisablei(GLenum cap, GLuint index) {
  VKGL_CTX();
  if (cap != GL_BLEND || index >= kColours) stop("glDisablei", "0x%x index %u", cap, index);
  ctx.blend_on[index] = false;
}
GLboolean glIsEnabled(GLenum cap) {
  VKGL_CTX();
  const int c = cap_of(cap);
  if (c < 0) stop("glIsEnabled", "0x%x", cap);
  return c == kCapBlend ? ctx.blend_on[0] : ctx.cap[c];
}
GLboolean glIsEnabledi(GLenum cap, GLuint index) {
  VKGL_CTX();
  if (cap != GL_BLEND || index >= kColours) stop("glIsEnabledi", "0x%x index %u", cap, index);
  return ctx.blend_on[index];
}

void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
  VKGL_CTX();
  ctx.viewport[0] = x, ctx.viewport[1] = y, ctx.viewport[2] = w, ctx.viewport[3] = h;
}
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
  VKGL_CTX();
  ctx.scissor[0] = x, ctx.scissor[1] = y, ctx.scissor[2] = w, ctx.scissor[3] = h;
}
void glFrontFace(GLenum mode) {
  VKGL_CTX();
  if (mode != GL_CW && mode != GL_CCW) return ctx.set_error(GL_INVALID_ENUM);
  ctx.front_face = mode;
}
void glCullFace(GLenum mode) {
  VKGL_CTX();
  if (mode != GL_FRONT && mode != GL_BACK && mode != GL_FRONT_AND_BACK)
    return ctx.set_error(GL_INVALID_ENUM);
  ctx.cull_face = mode;
}
void glDepthFunc(GLenum func) {
  VKGL_CTX();
  if (func < GL_NEVER || func > GL_ALWAYS) return ctx.set_error(GL_INVALID_ENUM);
  ctx.depth_func = func;
}
void glDepthMask(GLboolean flag) {
  VKGL_CTX();
  ctx.depth_mask = flag != GL_FALSE;
}
void glStencilMask(GLuint mask) {
  VKGL_CTX();
  ctx.stencil_mask = mask;
}
void glStencilFunc(GLenum func, GLint ref, GLuint mask) {
  VKGL_CTX();
  if (func < GL_NEVER || func > GL_ALWAYS) return ctx.set_error(GL_INVALID_ENUM);
  ctx.stencil_func = func, ctx.stencil_ref = ref, ctx.stencil_value_mask = mask;
}
void glStencilOp(GLenum fail, GLenum zfail, GLenum zpass) {
  VKGL_CTX();
  for (GLenum op : {fail, zfail, zpass})
    if (op != GL_KEEP && op != GL_ZERO && op != GL_REPLACE && op != GL_INCR && op != GL_DECR &&
        op != GL_INVERT && op != GL_INCR_WRAP && op != GL_DECR_WRAP)
      return ctx.set_error(GL_INVALID_ENUM);
  ctx.stencil_fail = fail, ctx.stencil_zfail = zfail, ctx.stencil_zpass = zpass;
}
// One stencil state for both faces: the calls that name a face take GL_FRONT_AND_BACK alone.
void glStencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask) {
  if (face != GL_FRONT_AND_BACK) stop("glStencilFuncSeparate", "for one face (0x%x)", face);
  glStencilFunc(func, ref, mask);
}
void glStencilOpSeparate(GLenum face, GLenum fail, GLenum zfail, GLenum zpass) {
  if (face != GL_FRONT_AND_BACK) stop("glStencilOpSeparate", "for one face (0x%x)", face);
  glStencilOp(fail, zfail, zpass);
}
void glStencilMaskSeparate(GLenum face, GLuint mask) {
  if (face != GL_FRONT_AND_BACK) stop("glStencilMaskSeparate", "for one face (0x%x)", face);
  glStencilMask(mask);
}
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
  VKGL_CTX();
  for (auto& m : ctx.mask) m[0] = r, m[1] = g, m[2] = b, m[3] = a;
}
void glColorMaski(GLuint index, GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
  VKGL_CTX();
  if (index >= kColours) stop("glColorMaski", "index %u", index);
  ctx.mask[index][0] = r, ctx.mask[index][1] = g, ctx.mask[index][2] = b, ctx.mask[index][3] = a;
}

void glBlendFuncSeparate(GLenum src_rgb, GLenum dst_rgb, GLenum src_a, GLenum dst_a) {
  VKGL_CTX();
  if (!blend_factor(src_rgb) || !blend_factor(dst_rgb) || !blend_factor(src_a) ||
      !blend_factor(dst_a))
    return ctx.set_error(GL_INVALID_ENUM);
  ctx.blend.src_rgb = src_rgb, ctx.blend.dst_rgb = dst_rgb;
  ctx.blend.src_a = src_a, ctx.blend.dst_a = dst_a;
}
void glBlendFunc(GLenum src, GLenum dst) { glBlendFuncSeparate(src, dst, src, dst); }
void glBlendEquationSeparate(GLenum rgb, GLenum alpha) {
  VKGL_CTX();
  if (!blend_eq(rgb) || !blend_eq(alpha)) return ctx.set_error(GL_INVALID_ENUM);
  ctx.blend.eq_rgb = rgb, ctx.blend.eq_a = alpha;
}
void glBlendEquation(GLenum mode) { glBlendEquationSeparate(mode, mode); }
void glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  VKGL_CTX();
  ctx.blend_colour[0] = r, ctx.blend_colour[1] = g;
  ctx.blend_colour[2] = b, ctx.blend_colour[3] = a;
}

void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  VKGL_CTX();
  ctx.clear_colour[0] = r, ctx.clear_colour[1] = g;
  ctx.clear_colour[2] = b, ctx.clear_colour[3] = a;
}
void glClearDepthf(GLfloat d) {
  VKGL_CTX();
  ctx.clear_depth = d < 0 ? 0 : d > 1 ? 1 : d;
}
void glClearStencil(GLint s) {
  VKGL_CTX();
  ctx.clear_stencil = s;
}

void glPixelStorei(GLenum pname, GLint param) {
  VKGL_CTX();
  switch (pname) {
    case GL_PACK_ALIGNMENT: ctx.pack.alignment = param; break;
    case GL_UNPACK_ALIGNMENT: ctx.unpack.alignment = param; break;
    case GL_UNPACK_ROW_LENGTH: ctx.unpack.row_length = param; break;
    case GL_UNPACK_SKIP_ROWS: ctx.unpack.skip_rows = param; break;
    case GL_UNPACK_SKIP_PIXELS: ctx.unpack.skip_pixels = param; break;
    default: stop("glPixelStorei", "0x%x", pname);
  }
}

void glGetIntegerv(GLenum pname, GLint* data) {
  VKGL_CTX();
  double v[4];
  const int n = get(ctx, pname, v);
  for (int i = 0; i < n; ++i) data[i] = GLint(llround(v[i]));
}
void glGetBooleanv(GLenum pname, GLboolean* data) {
  VKGL_CTX();
  double v[4];
  const int n = get(ctx, pname, v);
  for (int i = 0; i < n; ++i) data[i] = v[i] != 0;
}
void glGetFloatv(GLenum pname, GLfloat* data) {
  VKGL_CTX();
  double v[4];
  const int n = get(ctx, pname, v);
  for (int i = 0; i < n; ++i) data[i] = GLfloat(v[i]);
}
void glGetBooleani_v(GLenum pname, GLuint index, GLboolean* data) {
  VKGL_CTX();
  if (pname != GL_COLOR_WRITEMASK || index >= kColours)
    stop("glGetBooleani_v", "0x%x index %u", pname, index);
  for (int i = 0; i < 4; ++i) data[i] = ctx.mask[index][i];
}
void glGetIntegeri_v(GLenum pname, GLuint index, GLint* data) {
  VKGL_CTX();
  if (pname != GL_UNIFORM_BUFFER_BINDING || index >= kBindings)
    stop("glGetIntegeri_v", "0x%x index %u", pname, index);
  *data = GLint(ctx.ubo[index].buffer);
}
void glGetInteger64i_v(GLenum pname, GLuint index, GLint64* data) {
  VKGL_CTX();
  if (index >= kBindings) stop("glGetInteger64i_v", "index %u", index);
  if (pname == GL_UNIFORM_BUFFER_START) *data = ctx.ubo[index].offset;
  else if (pname == GL_UNIFORM_BUFFER_SIZE) *data = ctx.ubo[index].size;
  else stop("glGetInteger64i_v", "0x%x", pname);
}

const GLubyte* glGetString(GLenum name) {
  VKGL_CTX();
  static char version[128];
  static const bool made = [] {
    // VKGL_BUILD names the shader translator's sources (app/build.sh): a program binary made by
    // another one is not loaded, and none of the GLES driver's is.
    int n = snprintf(version, sizeof version, "OpenGL ES 3.2 vkgl " VKGL_BUILD " driver %08x ",
                     dev.props.driverVersion);
    for (int i = 0; i < 8; ++i)
      n += snprintf(version + n, sizeof version - size_t(n), "%02x", dev.props.pipelineCacheUUID[i]);
    return true;
  }();
  (void)made;
  switch (name) {
    case GL_RENDERER: return reinterpret_cast<const GLubyte*>(dev.props.deviceName);
    case GL_VERSION: return reinterpret_cast<const GLubyte*>(version);
    case GL_VENDOR: return reinterpret_cast<const GLubyte*>("vkgl");
    case GL_EXTENSIONS:
      return reinterpret_cast<const GLubyte*>(
          dev.timestamp_bits != 0
              ? "GL_EXT_copy_image GL_EXT_draw_buffers_indexed GL_EXT_texture_border_clamp "
                "GL_EXT_disjoint_timer_query"
              : "GL_EXT_copy_image GL_EXT_draw_buffers_indexed GL_EXT_texture_border_clamp");
    default: ctx.set_error(GL_INVALID_ENUM); return nullptr;
  }
}

void glFinish() { finish(); }
void glFlush() { submit(); }
