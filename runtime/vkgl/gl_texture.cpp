// Textures, samplers, renderbuffers, uploads and copies between images.
#include <string.h>

#include <string_view>
#include <unordered_map>

#include "state.h"
#include "trace.h"

namespace vkgl {
namespace {

VkFormat vk_format(GLenum internal, const char* call) {
  switch (internal) {
    case GL_RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
    case GL_R8: return VK_FORMAT_R8_UNORM;
    case GL_DEPTH24_STENCIL8: return VK_FORMAT_D24_UNORM_S8_UINT;
    default: stop(call, "internal format 0x%x", internal);
  }
}

uint32_t pixel_bytes(VkFormat f) { return f == VK_FORMAT_R8_UNORM ? 1 : 4; }

void check_transfer(VkFormat f, GLenum format, GLenum type, const char* call) {
  const bool ok = f == VK_FORMAT_R8G8B8A8_UNORM ? format == GL_RGBA && type == GL_UNSIGNED_BYTE
                  : f == VK_FORMAT_R8_UNORM
                      ? format == GL_RED && type == GL_UNSIGNED_BYTE
                      : format == GL_DEPTH_STENCIL && type == GL_UNSIGNED_INT_24_8;
  if (!ok) stop(call, "format 0x%x type 0x%x for an image of format %d", format, type, int(f));
}

// `data` as the unpack state lays it out, into the rectangle of `level`.
void upload(Context& ctx, Image* im, uint32_t level, uint32_t x, uint32_t y, uint32_t w,
            uint32_t h, const void* data, const char* call) {
  if (w == 0 || h == 0) return;
  if (ctx.unpack_buffer != 0) stop(call, "from a pixel unpack buffer");
  flush_image(im);
  const uint32_t bpp = pixel_bytes(im->format);
  const uint32_t row = ctx.unpack.row_length > 0 ? uint32_t(ctx.unpack.row_length) : w;
  const uint32_t align = uint32_t(ctx.unpack.alignment);
  const size_t stride = (size_t(row) * bpp + align - 1) / align * align;
  const uint8_t* from = static_cast<const uint8_t*>(data) + size_t(ctx.unpack.skip_rows) * stride +
                        size_t(ctx.unpack.skip_pixels) * bpp;
  const bool depth = is_depth(im->format);
  // A depth/stencil image's aspects are copied apart: the depth as a word with the value in its
  // low 24 bits, the stencil as a byte, where GL's 24_8 word has the depth in the high bits.
  const size_t bytes = size_t(w) * h * bpp;
  const size_t total = depth ? bytes + size_t(w) * h : bytes;
  const Span at = stage(total, 4);
  if (depth) {
    uint8_t* stencil = at.data + bytes;
    for (uint32_t r = 0; r < h; ++r) {
      const uint8_t* line = from + r * stride;
      uint8_t* out = at.data + size_t(r) * w * 4;
      for (uint32_t c = 0; c < w; ++c) {
        uint32_t word;
        memcpy(&word, line + 4 * c, 4);
        const uint32_t d = word >> 8;
        memcpy(out + 4 * c, &d, 4);
        *stencil++ = uint8_t(word);
      }
    }
  } else if (stride == size_t(w) * bpp) {
    memcpy(at.data, from, bytes);
  } else {
    for (uint32_t r = 0; r < h; ++r)
      memcpy(at.data + size_t(r) * w * bpp, from + r * stride, size_t(w) * bpp);
  }
  // Into the buffer that runs first when the open submission has not used the image: the render
  // pass stays open.
  const VkCommandBuffer c = im->used == serial() ? (end_pass(), cmd()) : pre_cmd();
  transition(c, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_WRITE_BIT, true);
  VkBufferImageCopy copy[2] = {};
  uint32_t n = 0;
  copy[n].bufferOffset = at.offset;
  copy[n].imageSubresource = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                       : VK_IMAGE_ASPECT_COLOR_BIT),
                              level, 0, 1};
  copy[n].imageOffset = {int32_t(x), int32_t(y), 0};
  copy[n].imageExtent = {w, h, 1};
  ++n;
  if (depth) {
    copy[n] = copy[0];
    copy[n].bufferOffset = at.offset + bytes;
    copy[n].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    ++n;
  }
  if (trace::on) trace::copy_begin(c, "upload", im, w, h);
  vk.vkCmdCopyBufferToImage(c, at.buffer, im->handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n,
                            copy);
  if (trace::on) trace::copy_end(c);
  transition(c, im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, false);
  ++g_stats.uploads;
  g_stats.upload_bytes += total;
}

void replace_image(Image** at, Image* made) {
  if (*at != nullptr) {
    flush_image(*at);
    forget_image((*at)->id);
    drop_image(*at);
  }
  *at = made;
}

// The samplers made, one a state: kept for good (a game has few distinct states, and a descriptor
// set may name any of them).
struct SamplerKey {
  SamplerState state;  // 4-byte members only: compared and hashed as bytes
  uint32_t mipmapped;
};
static_assert(sizeof(SamplerKey) == sizeof(SamplerState) + 4, "no padding");
struct SamplerKeys {
  size_t operator()(const SamplerKey& k) const {
    return std::hash<std::string_view>{}({reinterpret_cast<const char*>(&k), sizeof k});
  }
  bool operator()(const SamplerKey& a, const SamplerKey& b) const {
    return memcmp(&a, &b, sizeof a) == 0;
  }
};
std::unordered_map<SamplerKey, VkSampler, SamplerKeys, SamplerKeys> g_samplers;

VkSamplerAddressMode address(GLenum wrap) {
  switch (wrap) {
    case GL_REPEAT: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case GL_MIRRORED_REPEAT: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case GL_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  }
}

VkSampler make_sampler(const SamplerState& s, bool mipmapped, const char* call) {
  VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  ci.magFilter = s.mag == GL_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  ci.minFilter = s.min == GL_LINEAR || s.min == GL_LINEAR_MIPMAP_NEAREST ||
                         s.min == GL_LINEAR_MIPMAP_LINEAR
                     ? VK_FILTER_LINEAR
                     : VK_FILTER_NEAREST;
  ci.mipmapMode = mipmapped && (s.min == GL_NEAREST_MIPMAP_LINEAR || s.min == GL_LINEAR_MIPMAP_LINEAR)
                      ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                      : VK_SAMPLER_MIPMAP_MODE_NEAREST;
  ci.addressModeU = address(s.wrap_s), ci.addressModeV = address(s.wrap_t);
  ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (mipmapped) {
    ci.minLod = s.min_lod > 0 ? s.min_lod : 0;
    ci.maxLod = s.max_lod > ci.minLod ? s.max_lod : ci.minLod;
  } else {
    // Level 0 only, the choice between the two filters kept (the Vulkan specification's note on
    // VkSamplerCreateInfo gives these values for GL_NEAREST and GL_LINEAR).
    ci.minLod = 0, ci.maxLod = 0.25f;
  }
  VkSamplerCustomBorderColorCreateInfoEXT custom = {
      VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
  ci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
  if (s.wrap_s == GL_CLAMP_TO_BORDER || s.wrap_t == GL_CLAMP_TO_BORDER) {
    const float* b = s.border;
    const bool black = b[0] == 0 && b[1] == 0 && b[2] == 0;
    if (black && b[3] == 0) {
    } else if (black && b[3] == 1) {
      ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    } else if (b[0] == 1 && b[1] == 1 && b[2] == 1 && b[3] == 1) {
      ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    } else {
      if (!dev.custom_border) stop(call, "a border colour without VK_EXT_custom_border_color");
      ci.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
      memcpy(custom.customBorderColor.float32, b, sizeof s.border);
      custom.format = dev.border_without_format ? VK_FORMAT_UNDEFINED : VK_FORMAT_R8G8B8A8_UNORM;
      ci.pNext = &custom;
    }
  }
  VkSampler made;
  check(vk.vkCreateSampler(dev.device, &ci, nullptr, &made), "vkCreateSampler");
  return made;
}

// glTexParameter* and glSamplerParameter*: false for a name that is not a sampler's.
bool set_sampler(Context& ctx, SamplerState& s, GLenum pname, GLint i, float f) {
  switch (pname) {
    case GL_TEXTURE_MIN_FILTER: s.min = GLenum(i); break;
    case GL_TEXTURE_MAG_FILTER: s.mag = GLenum(i); break;
    case GL_TEXTURE_WRAP_S: s.wrap_s = GLenum(i); break;
    case GL_TEXTURE_WRAP_T: s.wrap_t = GLenum(i); break;
    case GL_TEXTURE_MIN_LOD: s.min_lod = f; break;
    case GL_TEXTURE_MAX_LOD: s.max_lod = f; break;
    case GL_TEXTURE_COMPARE_MODE:
      if (i != GL_NONE) stop("glTexParameter", "a comparing sampler");
      s.compare_mode = GLenum(i);
      break;
    default: return false;
  }
  (void)ctx;
  return true;
}

bool get_sampler(const SamplerState& s, GLenum pname, float* v) {
  switch (pname) {
    case GL_TEXTURE_MIN_FILTER: *v = float(s.min); break;
    case GL_TEXTURE_MAG_FILTER: *v = float(s.mag); break;
    case GL_TEXTURE_WRAP_S: *v = float(s.wrap_s); break;
    case GL_TEXTURE_WRAP_T: *v = float(s.wrap_t); break;
    case GL_TEXTURE_MIN_LOD: *v = s.min_lod; break;
    case GL_TEXTURE_MAX_LOD: *v = s.max_lod; break;
    case GL_TEXTURE_COMPARE_MODE: *v = float(s.compare_mode); break;
    case GL_TEXTURE_BORDER_COLOR: memcpy(v, s.border, sizeof s.border); break;
    default: return false;
  }
  return true;
}

SamplerObject* sampler_object(GLuint name, const char* call) {
  SamplerObject* s = objects.samplers.get(name);
  if (s == nullptr) stop(call, "of an unknown sampler");
  return s;
}

// The image behind a name of glCopyImageSubData.
Image* copy_image(GLuint name, GLenum target, const char* call) {
  if (target == GL_TEXTURE_2D) {
    Texture* t = objects.textures.get(name);
    if (t != nullptr) return t->image;
  } else if (target == GL_RENDERBUFFER) {
    Renderbuffer* r = objects.renderbuffers.get(name);
    if (r != nullptr) return r->image;
  } else {
    stop(call, "target 0x%x", target);
  }
  return nullptr;
}

}  // namespace

Texture* texture_of(Context& ctx, const char* call) {
  Texture* t = objects.textures.get(ctx.texture[ctx.active_unit]);
  if (t == nullptr) stop(call, "with no texture bound");
  return t;
}

VkSampler sampler_for(const SamplerState& s, bool mipmapped, VkSampler made[2], const char* call) {
  if (made[mipmapped] != VK_NULL_HANDLE) return made[mipmapped];
  const SamplerKey key = {s, mipmapped};
  const auto found = g_samplers.find(key);
  if (found != g_samplers.end()) return made[mipmapped] = found->second;
  if (g_samplers.size() >= 2000) stop(call, "more than 2000 distinct samplers");
  return made[mipmapped] = g_samplers.emplace(key, make_sampler(s, mipmapped, call)).first->second;
}

}  // namespace vkgl

using namespace vkgl;

void glActiveTexture(GLenum texture) {
  VKGL_CTX();
  if (texture < GL_TEXTURE0 || texture >= GL_TEXTURE0 + kUnits)
    return ctx.set_error(GL_INVALID_ENUM);
  ctx.active_unit = texture - GL_TEXTURE0;
}

void glGenTextures(GLsizei n, GLuint* textures) {
  for (GLsizei i = 0; i < n; ++i) textures[i] = objects.textures.add(new Texture);
}

void glDeleteTextures(GLsizei n, const GLuint* textures) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    const GLuint name = textures[i];
    Texture* t = objects.textures.get(name);
    if (t == nullptr) continue;
    for (GLuint& bound : ctx.texture)
      if (bound == name) bound = 0;
    // As GL: detached from the bound framebuffers.
    for (const GLuint fbo : {ctx.draw_fbo, ctx.read_fbo}) {
      Framebuffer* f = objects.framebuffers.get(fbo);
      if (f == nullptr) continue;
      for (Attachment* a : {&f->colour[0], &f->colour[1], &f->depth})
        if (a->kind == GL_TEXTURE && a->name == name) *a = {};
    }
    replace_image(&t->image, nullptr);
    objects.textures.remove(name);
    delete t;
  }
}

void glBindTexture(GLenum target, GLuint texture) {
  VKGL_CTX();
  if (target != GL_TEXTURE_2D) stop("glBindTexture", "target 0x%x", target);
  if (texture != 0 && objects.textures.get(texture) == nullptr)
    stop("glBindTexture", "of a name glGenTextures did not make");
  ctx.texture[ctx.active_unit] = texture;
}

void glTexStorage2D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h) {
  VKGL_CTX();
  if (target != GL_TEXTURE_2D) stop("glTexStorage2D", "target 0x%x", target);
  Texture* t = texture_of(ctx, "glTexStorage2D");
  if (t->immutable) return ctx.set_error(GL_INVALID_OPERATION);
  uint32_t most = 1;
  while ((w >> most) != 0 || (h >> most) != 0) ++most;
  if (w < 1 || h < 1 || levels < 1 || uint32_t(w) > dev.props.limits.maxImageDimension2D ||
      uint32_t(h) > dev.props.limits.maxImageDimension2D)
    return ctx.set_error(GL_INVALID_VALUE);
  if (uint32_t(levels) > most) return ctx.set_error(GL_INVALID_OPERATION);
  replace_image(&t->image, make_image(vk_format(internal, "glTexStorage2D"), uint32_t(w),
                                      uint32_t(h), uint32_t(levels)));
  t->immutable = true, t->internal = internal;
}

void glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border,
                  GLenum format, GLenum type, const void* pixels) {
  VKGL_CTX();
  if (target != GL_TEXTURE_2D || level != 0 || border != 0)
    stop("glTexImage2D", "target 0x%x level %d border %d", target, level, border);
  Texture* t = texture_of(ctx, "glTexImage2D");
  if (t->immutable) return ctx.set_error(GL_INVALID_OPERATION);
  if (w < 1 || h < 1 || uint32_t(w) > dev.props.limits.maxImageDimension2D ||
      uint32_t(h) > dev.props.limits.maxImageDimension2D)
    return ctx.set_error(GL_INVALID_VALUE);
  const VkFormat f = vk_format(GLenum(internal), "glTexImage2D");
  check_transfer(f, format, type, "glTexImage2D");
  Image* im = t->image;
  if (im == nullptr || im->format != f || im->width != uint32_t(w) || im->height != uint32_t(h))
    replace_image(&t->image, make_image(f, uint32_t(w), uint32_t(h), 1));
  t->internal = GLenum(internal);
  if (pixels != nullptr)
    upload(ctx, t->image, 0, 0, 0, uint32_t(w), uint32_t(h), pixels, "glTexImage2D");
}

void glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h,
                     GLenum format, GLenum type, const void* pixels) {
  VKGL_CTX();
  if (target != GL_TEXTURE_2D) stop("glTexSubImage2D", "target 0x%x", target);
  Texture* t = texture_of(ctx, "glTexSubImage2D");
  Image* im = t->image;
  if (im == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
  if (level < 0 || uint32_t(level) >= im->levels || x < 0 || y < 0 || w < 0 || h < 0 ||
      uint32_t(x + w) > (im->width >> level ? im->width >> level : 1) ||
      uint32_t(y + h) > (im->height >> level ? im->height >> level : 1))
    return ctx.set_error(GL_INVALID_VALUE);
  check_transfer(im->format, format, type, "glTexSubImage2D");
  upload(ctx, im, uint32_t(level), uint32_t(x), uint32_t(y), uint32_t(w), uint32_t(h), pixels,
         "glTexSubImage2D");
}

void glTexParameteri(GLenum target, GLenum pname, GLint param) {
  VKGL_CTX();
  if (target != GL_TEXTURE_2D) stop("glTexParameteri", "target 0x%x", target);
  Texture* t = texture_of(ctx, "glTexParameteri");
  if (pname == GL_TEXTURE_MAX_LEVEL) {
    t->max_level = param;
  } else if (pname == GL_DEPTH_STENCIL_TEXTURE_MODE) {
    if (param != GL_DEPTH_COMPONENT && param != GL_STENCIL_INDEX)
      return ctx.set_error(GL_INVALID_ENUM);
    t->depth_mode = GLenum(param);
  } else if (set_sampler(ctx, t->own, pname, param, float(param))) {
    t->made[0] = t->made[1] = VK_NULL_HANDLE;
  } else {
    stop("glTexParameteri", "0x%x", pname);
  }
}

void glGetTexParameteriv(GLenum target, GLenum pname, GLint* params) {
  VKGL_CTX();
  if (target != GL_TEXTURE_2D) stop("glGetTexParameteriv", "target 0x%x", target);
  Texture* t = texture_of(ctx, "glGetTexParameteriv");
  float v[4];
  if (pname == GL_TEXTURE_MAX_LEVEL) *params = t->max_level;
  else if (pname == GL_DEPTH_STENCIL_TEXTURE_MODE) *params = GLint(t->depth_mode);
  else if (pname != GL_TEXTURE_BORDER_COLOR && get_sampler(t->own, pname, v)) *params = GLint(v[0]);
  else stop("glGetTexParameteriv", "0x%x", pname);
}

void glGenSamplers(GLsizei n, GLuint* samplers) {
  for (GLsizei i = 0; i < n; ++i) samplers[i] = objects.samplers.add(new SamplerObject);
}
void glDeleteSamplers(GLsizei n, const GLuint* samplers) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    SamplerObject* s = objects.samplers.get(samplers[i]);
    if (s == nullptr) continue;
    for (GLuint& bound : ctx.sampler)
      if (bound == samplers[i]) bound = 0;
    objects.samplers.remove(samplers[i]);
    delete s;
  }
}
void glBindSampler(GLuint unit, GLuint sampler) {
  VKGL_CTX();
  if (unit >= kUnits) return ctx.set_error(GL_INVALID_VALUE);
  if (sampler != 0 && objects.samplers.get(sampler) == nullptr)
    return ctx.set_error(GL_INVALID_OPERATION);
  ctx.sampler[unit] = sampler;
}
void glSamplerParameteri(GLuint sampler, GLenum pname, GLint param) {
  VKGL_CTX();
  SamplerObject* s = sampler_object(sampler, "glSamplerParameteri");
  if (!set_sampler(ctx, s->state, pname, param, float(param)))
    stop("glSamplerParameteri", "0x%x", pname);
  s->made[0] = s->made[1] = VK_NULL_HANDLE;
}
void glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat param) {
  VKGL_CTX();
  SamplerObject* s = sampler_object(sampler, "glSamplerParameterf");
  if (!set_sampler(ctx, s->state, pname, GLint(param), param))
    stop("glSamplerParameterf", "0x%x", pname);
  s->made[0] = s->made[1] = VK_NULL_HANDLE;
}
void glSamplerParameterfv(GLuint sampler, GLenum pname, const GLfloat* param) {
  VKGL_CTX();
  SamplerObject* s = sampler_object(sampler, "glSamplerParameterfv");
  if (pname == GL_TEXTURE_BORDER_COLOR) memcpy(s->state.border, param, sizeof s->state.border);
  else if (!set_sampler(ctx, s->state, pname, GLint(param[0]), param[0]))
    stop("glSamplerParameterfv", "0x%x", pname);
  s->made[0] = s->made[1] = VK_NULL_HANDLE;
}
void glGetSamplerParameterfv(GLuint sampler, GLenum pname, GLfloat* params) {
  SamplerObject* s = sampler_object(sampler, "glGetSamplerParameterfv");
  if (!get_sampler(s->state, pname, params)) stop("glGetSamplerParameterfv", "0x%x", pname);
}
void glGetSamplerParameteriv(GLuint sampler, GLenum pname, GLint* params) {
  SamplerObject* s = sampler_object(sampler, "glGetSamplerParameteriv");
  float v[4];
  if (pname == GL_TEXTURE_BORDER_COLOR || !get_sampler(s->state, pname, v))
    stop("glGetSamplerParameteriv", "0x%x", pname);
  *params = GLint(v[0]);
}

void glGenRenderbuffers(GLsizei n, GLuint* renderbuffers) {
  for (GLsizei i = 0; i < n; ++i) renderbuffers[i] = objects.renderbuffers.add(new Renderbuffer);
}
void glDeleteRenderbuffers(GLsizei n, const GLuint* renderbuffers) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    const GLuint name = renderbuffers[i];
    Renderbuffer* r = objects.renderbuffers.get(name);
    if (r == nullptr) continue;
    if (ctx.renderbuffer == name) ctx.renderbuffer = 0;
    for (const GLuint fbo : {ctx.draw_fbo, ctx.read_fbo}) {
      Framebuffer* f = objects.framebuffers.get(fbo);
      if (f == nullptr) continue;
      for (Attachment* a : {&f->colour[0], &f->colour[1], &f->depth})
        if (a->kind == GL_RENDERBUFFER && a->name == name) *a = {};
    }
    replace_image(&r->image, nullptr);
    objects.renderbuffers.remove(name);
    delete r;
  }
}
void glBindRenderbuffer(GLenum target, GLuint renderbuffer) {
  VKGL_CTX();
  if (target != GL_RENDERBUFFER) return ctx.set_error(GL_INVALID_ENUM);
  ctx.renderbuffer = renderbuffer;
}
void glRenderbufferStorage(GLenum target, GLenum internal, GLsizei w, GLsizei h) {
  VKGL_CTX();
  Renderbuffer* r = objects.renderbuffers.get(ctx.renderbuffer);
  if (target != GL_RENDERBUFFER || r == nullptr) return ctx.set_error(GL_INVALID_OPERATION);
  if (w < 1 || h < 1) return ctx.set_error(GL_INVALID_VALUE);
  replace_image(&r->image, make_image(vk_format(internal, "glRenderbufferStorage"), uint32_t(w),
                                      uint32_t(h), 1));
}

void glCopyImageSubData(GLuint src, GLenum src_target, GLint src_level, GLint src_x, GLint src_y,
                        GLint src_z, GLuint dst, GLenum dst_target, GLint dst_level, GLint dst_x,
                        GLint dst_y, GLint dst_z, GLsizei w, GLsizei h, GLsizei d) {
  VKGL_CTX();
  Image* a = copy_image(src, src_target, "glCopyImageSubData");
  Image* b = copy_image(dst, dst_target, "glCopyImageSubData");
  if (a == nullptr || b == nullptr) return ctx.set_error(GL_INVALID_VALUE);
  if (src_z != 0 || dst_z != 0 || d != 1) stop("glCopyImageSubData", "of layers");
  if (a->format != b->format) stop("glCopyImageSubData", "between formats");
  if (a == b) stop("glCopyImageSubData", "of an image into itself");
  const auto inside = [w, h](const Image* im, GLint level, GLint x, GLint y) {
    if (level < 0 || uint32_t(level) >= im->levels || x < 0 || y < 0) return false;
    const uint32_t iw = im->width >> level ? im->width >> level : 1;
    const uint32_t ih = im->height >> level ? im->height >> level : 1;
    return uint32_t(x + w) <= iw && uint32_t(y + h) <= ih;
  };
  if (w < 0 || h < 0 || !inside(a, src_level, src_x, src_y) || !inside(b, dst_level, dst_x, dst_y))
    return ctx.set_error(GL_INVALID_VALUE);
  if (w == 0 || h == 0) return;
  end_pass();
  const VkCommandBuffer c = cmd();
  transition(c, a, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT, false);
  transition(c, b, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_WRITE_BIT, true);
  VkImageCopy copy = {};
  copy.srcSubresource = {aspects(a->format), uint32_t(src_level), 0, 1};
  copy.dstSubresource = {aspects(b->format), uint32_t(dst_level), 0, 1};
  copy.srcOffset = {src_x, src_y, 0};
  copy.dstOffset = {dst_x, dst_y, 0};
  copy.extent = {uint32_t(w), uint32_t(h), 1};
  if (trace::on) trace::copy_begin(c, "image copy", b, uint32_t(w), uint32_t(h));
  vk.vkCmdCopyImage(c, a->handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->handle,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  if (trace::on) trace::copy_end(c);
  a->used = b->used = serial();
}
