// Framebuffer objects, the render passes (vkCmdBeginRendering, opened lazily), clears and
// read-backs.
#include <string.h>

#include <utility>

#include "state.h"
#include "trace.h"
#include "window.h"

namespace vkgl {
namespace {

enum : uint32_t { kClearColour0 = 1, kClearColour1 = 2, kClearDepth = 4, kClearStencil = 8 };

// The pass of the images that are drawn into. It is begun at the first draw or scissored clear;
// a clear before that is one of its load operations.
struct Pass {
  bool current = false, begun = false;
  Target t;
  uint32_t clears = 0;
  VkClearColorValue colour[kColours];
  float depth = 0;
  uint32_t stencil = 0;
} g_pass,
    // The pass set aside, begun and not ended, while draws go into g_pass's images: the two share
    // no image, so which draws first does not matter. Draws that move between two pairs of
    // buffers, two at a time, would else end and begin a pass each time: a load and a store of
    // both images on the GPU, and on the RG DS a quarter of the render thread's time in the driver
    // (#308). It is recorded in a command buffer of its own (vk.h, park_buffer), so a GL call
    // that records anything but a draw or a clear into it ends both first (end_pass()). With the
    // current pass not yet begun, ending the one set aside is enough (leave_passes(),
    // flush_image()): nothing may be recorded into cmd() while a pass waits, for its later draws
    // run before it.
    g_parked;

// The draws recorded before a submission is handed over, at the next change of pass, without being
// asked: the GPU starts early and the last submission of a picture stays short.
constexpr uint64_t kSubmitDraws = 48;
uint64_t g_submitted_draws = 0;
// The most draws one open submission collects. Late draws hold the one above back, and with no
// present nothing else may end it: what is deleted meanwhile is not freed (#318). Draws, not the
// bytes waiting to be freed: command buffers and uniform chunks grow with the draws as well. In a
// replay of 12501 frames a frame had at most 275 draws and four in a row 679, so it does not
// apply while pictures are presented; 4096 draws held at most 109 MiB of deleted objects, and the
// replay with nothing read back peaked at 850 MiB of memory (llvmpipe).
constexpr uint64_t kOpenDraws = 4096;

// Whether the pass of `pass`'s images can take a draw or a clear of `t`'s.
bool same_target(const Target& pass, const Target& t) {
  return pass.colour_view[0] == t.colour_view[0] && pass.colour_view[1] == t.colour_view[1] &&
         pass.depth_view == t.depth_view && pass.colours == t.colours &&
         (!pass.depth_idle || t.depth_idle);
}

void begin_rendering() {
  Pass& p = g_pass;
  if (p.clears & (kClearDepth | kClearStencil)) p.t.depth_idle = false;
  const VkCommandBuffer c = cmd();
  VkRenderingAttachmentInfo colour[kColours] = {};
  for (uint32_t i = 0; i < kColours; ++i) {
    colour[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    Image* im = p.t.colour[i];
    if (im == nullptr) continue;
    const bool fresh = im->layout == VK_IMAGE_LAYOUT_UNDEFINED;
    if (trace::on)
      trace::use(im, p.clears & (kClearColour0 << i) ? "then cleared" : "then drawn on (loaded)");
    transition(c, im, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, true);
    im->used = serial();
    colour[i].imageView = p.t.colour_view[i];
    colour[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour[i].loadOp = p.clears & (kClearColour0 << i) ? VK_ATTACHMENT_LOAD_OP_CLEAR
                       : fresh                         ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                                       : VK_ATTACHMENT_LOAD_OP_LOAD;
    colour[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colour[i].clearValue.color = p.colour[i];
  }
  VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  VkRenderingAttachmentInfo stencil = depth;
  if (p.t.depth != nullptr) {
    Image* im = p.t.depth;
    const bool fresh = im->layout == VK_IMAGE_LAYOUT_UNDEFINED;
    if (trace::on) {
      const uint32_t both = p.clears & (kClearDepth | kClearStencil);
      trace::use(im, both == (kClearDepth | kClearStencil) ? "then cleared"
                     : both != 0                          ? "then half cleared"
                                                          : "then drawn on (loaded)");
    }
    transition(c, im, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                   VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
               true);
    im->used = serial();
    depth.imageView = p.t.depth_view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkAttachmentLoadOp keep =
        fresh ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.loadOp = p.clears & kClearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : keep;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {p.depth, p.stencil};
    stencil = depth;
    stencil.loadOp = p.clears & kClearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : keep;
    if (p.t.depth_idle && (p.clears & (kClearDepth | kClearStencil)) == 0) {
      depth.loadOp = stencil.loadOp = VK_ATTACHMENT_LOAD_OP_NONE_EXT;
      depth.storeOp = stencil.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    }
  }
  VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
  ri.renderArea = {{0, 0}, {p.t.width, p.t.height}};
  ri.layerCount = 1;
  ri.colorAttachmentCount = p.t.colours;
  ri.pColorAttachments = colour;
  if (p.t.depth != nullptr) ri.pDepthAttachment = &depth, ri.pStencilAttachment = &stencil;
  timestamp_begin();
  if (trace::on) {
    const Image* const both[2] = {p.t.colour[0], p.t.colour[1]};
    trace::pass_begin(c, both, p.t.depth, p.t.width, p.t.height, ri);
  }
  vk.vkCmdBeginRendering(c, &ri);
  p.begun = true;
  p.clears = 0;
  ++g_stats.passes;
  query_pass_begin();
}

// Whether neither of the two draws into an image of the other. A window's image is left out: it
// waits for its acquire in a part of the submission of its own.
bool apart(const Target& a, const Target& b) {
  if (a.flip || b.flip) return false;
  const Image* const of_a[3] = {a.colour[0], a.colour[1], a.depth};
  const Image* const of_b[3] = {b.colour[0], b.colour[1], b.depth};
  for (const Image* x : of_a)
    for (const Image* y : of_b)
      if (x != nullptr && x == y) return false;
  return true;
}

// Whether a pass may be set aside: an occlusion query and the timed passes belong to one command
// buffer.
bool may_park() {
  return !dev.timestamps && !trace::on && (t_context == nullptr || t_context->query == 0);
}

// Ends the pass set aside; the recording goes on after both. The current pass has not begun, or
// has just been ended.
void end_parked() {
  swap_buffers();
  vk.vkCmdEndRendering(cmd());
  join_buffers();
  g_parked.current = g_parked.begun = false;
}

bool uses(const Pass& p, const Image* im) {
  return p.current && (p.t.colour[0] == im || p.t.colour[1] == im || p.t.depth == im);
}

// Makes `t` the pass's images, without beginning it.
void select(const Target& t) {
  Pass& p = g_pass;
  if (p.current && same_target(p.t, t)) return;
  if (p.current && p.begun && may_park()) {
    if (g_parked.current && same_target(g_parked.t, t)) {
      std::swap(p, g_parked);
      swap_buffers();
      return;
    }
    if (!g_parked.current && apart(p.t, t)) {
      g_parked = p;
      park_buffer();
      p.begun = false, p.clears = 0, p.t = t;
      return;
    }
  }
  end_pass();
  p.current = true, p.begun = false, p.clears = 0, p.t = t;
}

}  // namespace

void end_pass() {
  Pass& p = g_pass;
  if (!p.current) return;
  if (!p.begun && p.clears != 0) begin_rendering();
  if (p.begun) {
    query_pass_end();
    vk.vkCmdEndRendering(cmd());
    if (trace::on) trace::pass_end(cmd());
    timestamp_end();
  }
  p.current = p.begun = false;
  if (g_parked.current) end_parked();
}

void leave_passes() {
  if (pass_running())
    end_pass();
  else if (g_parked.current)
    end_parked();
}

void maybe_submit(const Target& t) {
  // Ends both passes and waits for the late draws' pipelines, whatever else would hold it back.
  if (open_draws() >= kOpenDraws) {
    ++g_stats.bound_submits;
    submit();
    g_submitted_draws = g_stats.draws;
    return;
  }
  if (g_pass.current && same_target(g_pass.t, t)) return;
  if (g_parked.current && same_target(g_parked.t, t)) return;
  // A submission now would wait for the pipelines the draws after may be made beside.
  if (late_pending()) return;
  if (g_stats.draws - g_submitted_draws < kSubmitDraws) return;
  g_submitted_draws = g_stats.draws;
  submit();
}

void mark_depth_idle(const Context& ctx, Target* t) {
  // The test off, or passing everything and writing nothing (how pica-replay turns it off).
  const bool uses = ctx.cap[kCapDepth] && (ctx.depth_func != GL_ALWAYS || ctx.depth_mask);
  t->depth_idle = !uses && !ctx.cap[kCapStencil] && t->depth != nullptr && dev.load_none;
}

void begin_pass(const Target& t) {
  select(t);
  if (!g_pass.begun) begin_rendering();
}

// The pass's commands end elsewhere (vk.h, late_end): no more are recorded for it.
void pass_detach() { g_pass.current = g_pass.begun = false; }

bool pass_running() { return g_pass.current && g_pass.begun; }

bool pass_uses(const Image* im) { return uses(g_pass, im) || uses(g_parked, im); }

void flush_image(const Image* im) {
  if (!pass_uses(im)) return;
  // Only the one set aside uses it: a clear waiting for the current pass stays that pass's start.
  if (!g_pass.begun && !uses(g_pass, im))
    end_parked();
  else
    end_pass();
}

Framebuffer* framebuffer_of(GLuint name, const char* call) {
  if (name == 0) {
    Context& ctx = context(call);
    if (ctx.window == nullptr) stop(call, "of the default framebuffer with no window surface");
    return &ctx.window_fb;
  }
  Framebuffer* f = objects.framebuffers.get(name);
  if (f == nullptr) stop(call, "of an unknown framebuffer");
  return f;
}

Image* attachment_image(const Attachment& a) {
  if (a.kind == GL_TEXTURE) {
    const Texture* t = objects.textures.get(a.name);
    return t != nullptr ? t->image : nullptr;
  }
  if (a.kind == GL_BACK) return window_image(t_context->window);
  if (a.kind == GL_RENDERBUFFER) {
    const Renderbuffer* r = objects.renderbuffers.get(a.name);
    return r != nullptr ? r->image : nullptr;
  }
  return nullptr;
}

bool resolve_target(const Framebuffer& f, Target* t) {
  *t = Target();
  if (f.colour[0].kind == GL_BACK) {
    // With the surface lost there is nothing to draw on: a target of no size, which draws and
    // clears leave out. eglSwapBuffers says so.
    Image* im = window_image(t_context->window);
    if (im == nullptr) return true;
    t->colour[0] = im, t->colour_view[0] = im->attach;
    t->colours = 1, t->width = im->width, t->height = im->height;
    t->flip = true;
    return true;
  }
  t->width = t->height = UINT32_MAX;
  const auto add = [t](const Image* im, uint32_t level) {
    const uint32_t w = im->width >> level, h = im->height >> level;
    if (w < t->width) t->width = w ? w : 1;
    if (h < t->height) t->height = h ? h : 1;
  };
  bool any = false;
  for (uint32_t i = 0; i < kColours; ++i) {
    if (f.colour[i].kind == GL_NONE) continue;
    Image* im = attachment_image(f.colour[i]);
    if (im == nullptr || is_depth(im->format) || f.colour[i].level >= im->levels) return false;
    any = true;
    if (f.draw[i] == GL_NONE) continue;
    t->colour[i] = im;
    t->colour_view[i] = level_view(im, f.colour[i].level);
    t->colours = i + 1;
    add(im, f.colour[i].level);
  }
  if (f.depth.kind != GL_NONE) {
    Image* im = attachment_image(f.depth);
    if (im == nullptr || !is_depth(im->format) || f.depth.level >= im->levels) return false;
    any = true;
    t->depth = im;
    t->depth_view = level_view(im, f.depth.level);
    add(im, f.depth.level);
  }
  if (!any || t->width == UINT32_MAX) t->width = t->height = 0;
  return any;
}

namespace {

// The rectangle a clear covers: the target, or its part inside the scissor. False when empty.
bool clear_rect(const Context& ctx, const Target& t, VkRect2D* r) {
  int64_t x0 = 0, y0 = 0, x1 = t.width, y1 = t.height;
  if (ctx.cap[kCapScissor]) {
    const GLint* s = ctx.scissor;
    if (s[0] > x0) x0 = s[0];
    if (s[1] > y0) y0 = s[1];
    if (int64_t(s[0]) + s[2] < x1) x1 = int64_t(s[0]) + s[2];
    if (int64_t(s[1]) + s[3] < y1) y1 = int64_t(s[1]) + s[3];
  }
  if (x1 <= x0 || y1 <= y0) return false;
  const int64_t top = t.flip ? int64_t(t.height) - y1 : y0;
  *r = {{int32_t(x0), int32_t(top)}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
  return true;
}

struct Clear {
  uint32_t what = 0;
  VkClearColorValue colour[kColours];
  float depth = 0;
  uint32_t stencil = 0;
};

void clear(Context& ctx, const Target& t, const Clear& want) {
  uint32_t what = want.what;
  // A clear respects the write masks.
  for (uint32_t i = 0; i < kColours; ++i) {
    const bool* m = ctx.mask[i];
    if (!(what & (kClearColour0 << i))) continue;
    if (t.colour[i] == nullptr || (!m[0] && !m[1] && !m[2] && !m[3])) what &= ~(kClearColour0 << i);
    else if (!(m[0] && m[1] && m[2] && m[3])) stop("glClear", "with a partial colour mask");
  }
  if (t.depth == nullptr || !ctx.depth_mask) what &= ~uint32_t(kClearDepth);
  if (t.depth == nullptr || (ctx.stencil_mask & 0xFF) == 0) what &= ~uint32_t(kClearStencil);
  else if ((what & kClearStencil) && (ctx.stencil_mask & 0xFF) != 0xFF)
    stop("glClear", "with a partial stencil mask");
  VkRect2D rect;
  if (what == 0 || ctx.cap[kCapDiscard] || !clear_rect(ctx, t, &rect)) return;
  select(t);
  Pass& p = g_pass;
  const bool whole = rect.offset.x == 0 && rect.offset.y == 0 && rect.extent.width == t.width &&
                     rect.extent.height == t.height;
  // A load operation clears the render area only, which is the smallest of the images.
  const auto covered = [&t](const Image* im) {
    return im == nullptr || (im->width == t.width && im->height == t.height);
  };
  if (!p.begun && whole && covered(t.colour[0]) && covered(t.colour[1]) && covered(t.depth)) {
    for (uint32_t i = 0; i < kColours; ++i)
      if (what & (kClearColour0 << i)) p.colour[i] = want.colour[i];
    if (what & kClearDepth) p.depth = want.depth;
    if (what & kClearStencil) p.stencil = want.stencil;
    p.clears |= what;
    return;
  }
  if (!p.begun) begin_rendering();
  VkClearAttachment a[kColours + 1] = {};
  uint32_t n = 0;
  for (uint32_t i = 0; i < kColours; ++i)
    if (what & (kClearColour0 << i)) {
      a[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      a[n].colorAttachment = i;
      a[n++].clearValue.color = want.colour[i];
    }
  if (what & (kClearDepth | kClearStencil)) {
    a[n].aspectMask = (what & kClearDepth ? uint32_t(VK_IMAGE_ASPECT_DEPTH_BIT) : 0u) |
                      (what & kClearStencil ? uint32_t(VK_IMAGE_ASPECT_STENCIL_BIT) : 0u);
    a[n++].clearValue.depthStencil = {want.depth, want.stencil};
  }
  const VkClearRect r = {rect, 0, 1};
  vk.vkCmdClearAttachments(cmd(), n, a, 1, &r);
  if (trace::on) trace::clear_draw();
}

bool draw_target(Context& ctx, Target* t, const char* call) {
  Framebuffer* f = framebuffer_of(ctx.draw_fbo, call);
  if (!resolve_target(*f, t)) {
    ctx.set_error(GL_INVALID_FRAMEBUFFER_OPERATION);
    return false;
  }
  return true;
}

VkClearColorValue colour_value(const float* c) {
  VkClearColorValue v;
  for (int i = 0; i < 4; ++i) v.float32[i] = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
  return v;
}

void attach(Context& ctx, GLenum target, GLenum attachment, const Attachment& a) {
  GLuint name;
  if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) name = ctx.draw_fbo;
  else if (target == GL_READ_FRAMEBUFFER) name = ctx.read_fbo;
  else return ctx.set_error(GL_INVALID_ENUM);
  if (name == 0) return ctx.set_error(GL_INVALID_OPERATION);
  Framebuffer* f = framebuffer_of(name, "glFramebufferTexture2D");
  if (attachment == GL_COLOR_ATTACHMENT0) f->colour[0] = a;
  else if (attachment == GL_COLOR_ATTACHMENT1) f->colour[1] = a;
  else if (attachment == GL_DEPTH_STENCIL_ATTACHMENT) f->depth = a;
  else stop("glFramebufferTexture2D", "attachment 0x%x", attachment);
}

// The buffer read-backs go through: host cached where there is such memory.
Buf g_readback;
bool g_rows_as_shown = false;

}  // namespace
}  // namespace vkgl

using namespace vkgl;

void glGenFramebuffers(GLsizei n, GLuint* framebuffers) {
  for (GLsizei i = 0; i < n; ++i) framebuffers[i] = objects.framebuffers.add(new Framebuffer);
}
void glDeleteFramebuffers(GLsizei n, const GLuint* framebuffers) {
  VKGL_CTX();
  for (GLsizei i = 0; i < n; ++i) {
    Framebuffer* f = objects.framebuffers.get(framebuffers[i]);
    if (f == nullptr) continue;
    if (ctx.draw_fbo == framebuffers[i]) ctx.draw_fbo = 0;
    if (ctx.read_fbo == framebuffers[i]) ctx.read_fbo = 0;
    objects.framebuffers.remove(framebuffers[i]);
    delete f;
  }
}
void glBindFramebuffer(GLenum target, GLuint framebuffer) {
  VKGL_CTX();
  if (framebuffer != 0 && objects.framebuffers.get(framebuffer) == nullptr)
    stop("glBindFramebuffer", "of a name glGenFramebuffers did not make");
  if (target == GL_FRAMEBUFFER) ctx.draw_fbo = ctx.read_fbo = framebuffer;
  else if (target == GL_DRAW_FRAMEBUFFER) ctx.draw_fbo = framebuffer;
  else if (target == GL_READ_FRAMEBUFFER) ctx.read_fbo = framebuffer;
  else ctx.set_error(GL_INVALID_ENUM);
}

void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture,
                            GLint level) {
  VKGL_CTX();
  if (texture != 0 && textarget != GL_TEXTURE_2D)
    stop("glFramebufferTexture2D", "of target 0x%x", textarget);
  if (texture != 0 && (level < 0 || level > 15)) return ctx.set_error(GL_INVALID_VALUE);
  if (texture != 0 && objects.textures.get(texture) == nullptr)
    return ctx.set_error(GL_INVALID_OPERATION);
  Attachment a;
  if (texture != 0) a = {GL_TEXTURE, texture, uint32_t(level)};
  attach(ctx, target, attachment, a);
}
void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum rbtarget,
                               GLuint renderbuffer) {
  VKGL_CTX();
  if (renderbuffer != 0 && rbtarget != GL_RENDERBUFFER) return ctx.set_error(GL_INVALID_ENUM);
  Attachment a;
  if (renderbuffer != 0) a = {GL_RENDERBUFFER, renderbuffer};
  attach(ctx, target, attachment, a);
}

GLenum glCheckFramebufferStatus(GLenum target) {
  VKGL_CTX();
  const GLuint name = target == GL_READ_FRAMEBUFFER ? ctx.read_fbo : ctx.draw_fbo;
  if (name == 0)
    return ctx.window != nullptr ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_UNDEFINED;
  const Framebuffer* f = framebuffer_of(name, "glCheckFramebufferStatus");
  bool any = false;
  for (const Attachment* a : {&f->colour[0], &f->colour[1], &f->depth}) {
    if (a->kind == GL_NONE) continue;
    const Image* im = attachment_image(*a);
    if (im == nullptr || is_depth(im->format) != (a == &f->depth))
      return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
    any = true;
  }
  return any ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
}

void glDrawBuffers(GLsizei n, const GLenum* bufs) {
  VKGL_CTX();
  if (ctx.draw_fbo == 0) stop("glDrawBuffers", "of the default framebuffer");
  Framebuffer* f = framebuffer_of(ctx.draw_fbo, "glDrawBuffers");
  if (n < 0 || n > GLsizei(kColours)) stop("glDrawBuffers", "of %d buffers", n);
  for (uint32_t i = 0; i < kColours; ++i) {
    const GLenum b = GLsizei(i) < n ? bufs[i] : GL_NONE;
    if (b != GL_NONE && b != GL_COLOR_ATTACHMENT0 + i)
      return ctx.set_error(GL_INVALID_OPERATION);
    f->draw[i] = b;
  }
}

void glReadBuffer(GLenum src) {
  VKGL_CTX();
  if (ctx.read_fbo == 0) stop("glReadBuffer", "of the default framebuffer");
  Framebuffer* f = framebuffer_of(ctx.read_fbo, "glReadBuffer");
  if (src != GL_NONE && src != GL_COLOR_ATTACHMENT0 && src != GL_COLOR_ATTACHMENT1)
    return ctx.set_error(GL_INVALID_ENUM);
  f->read = src;
}

void glClear(GLbitfield mask) {
  VKGL_CTX();
  if (mask & ~(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT))
    return ctx.set_error(GL_INVALID_VALUE);
  Target t;
  if (!draw_target(ctx, &t, "glClear")) return;
  Clear c;
  if (mask & GL_COLOR_BUFFER_BIT)
    for (uint32_t i = 0; i < kColours; ++i)
      c.what |= kClearColour0 << i, c.colour[i] = colour_value(ctx.clear_colour);
  if (mask & GL_DEPTH_BUFFER_BIT) c.what |= kClearDepth, c.depth = ctx.clear_depth;
  if (mask & GL_STENCIL_BUFFER_BIT)
    c.what |= kClearStencil, c.stencil = uint32_t(ctx.clear_stencil) & 0xFF;
  clear(ctx, t, c);
}

void glClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat* value) {
  VKGL_CTX();
  Target t;
  if (!draw_target(ctx, &t, "glClearBufferfv")) return;
  Clear c;
  if (buffer == GL_COLOR && drawbuffer >= 0 && drawbuffer < GLint(kColours)) {
    c.what = kClearColour0 << drawbuffer;
    c.colour[drawbuffer] = colour_value(value);
  } else if (buffer == GL_DEPTH && drawbuffer == 0) {
    c.what = kClearDepth;
    c.depth = value[0] < 0 ? 0 : value[0] > 1 ? 1 : value[0];
  } else {
    stop("glClearBufferfv", "buffer 0x%x %d", buffer, drawbuffer);
  }
  clear(ctx, t, c);
}

void glClearBufferfi(GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil) {
  VKGL_CTX();
  if (buffer != GL_DEPTH_STENCIL || drawbuffer != 0)
    stop("glClearBufferfi", "buffer 0x%x %d", buffer, drawbuffer);
  Target t;
  if (!draw_target(ctx, &t, "glClearBufferfi")) return;
  Clear c;
  c.what = kClearDepth | kClearStencil;
  c.depth = depth < 0 ? 0 : depth > 1 ? 1 : depth;
  c.stencil = uint32_t(stencil) & 0xFF;
  clear(ctx, t, c);
}

void vkgl::read_window_rows_as_shown(bool on) { g_rows_as_shown = on; }

void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type,
                  void* pixels) {
  VKGL_CTX();
  // GL_DEPTH_STENCIL as GL_NV_read_depth_stencil has it: the tests read their buffers so.
  const bool depth = format == GL_DEPTH_STENCIL && type == GL_UNSIGNED_INT_24_8;
  if (!depth && (format != GL_RGBA || type != GL_UNSIGNED_BYTE))
    stop("glReadPixels", "format 0x%x type 0x%x", format, type);
  if (width < 0 || height < 0) return ctx.set_error(GL_INVALID_VALUE);
  const Framebuffer* f = framebuffer_of(ctx.read_fbo, "glReadPixels");
  if (!depth && f->read == GL_NONE) return ctx.set_error(GL_INVALID_OPERATION);
  const Attachment& a = depth ? f->depth : f->colour[f->read == GL_COLOR_ATTACHMENT1 ? 1 : 0];
  Image* im = attachment_image(a);
  if (im == nullptr || a.level >= im->levels)
    return ctx.set_error(GL_INVALID_FRAMEBUFFER_OPERATION);
  if (im->format != (depth ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_R8G8B8A8_UNORM))
    stop("glReadPixels", "of an image of format %d", int(im->format));
  const int64_t iw = im->width >> a.level ? im->width >> a.level : 1;
  const int64_t ih = im->height >> a.level ? im->height >> a.level : 1;
  // What lies inside the image; GL leaves the rest undefined.
  const int64_t x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
  const int64_t x1 = int64_t(x) + width < iw ? int64_t(x) + width : iw;
  const int64_t y1 = int64_t(y) + height < ih ? int64_t(y) + height : ih;
  if (x1 <= x0 || y1 <= y0) return;
  const uint32_t w = uint32_t(x1 - x0), h = uint32_t(y1 - y0);
  const bool flip = a.kind == GL_BACK && !g_rows_as_shown;  // a window's rows are top down
  // Four bytes a texel; a depth/stencil image's stencil bytes follow its depth words.
  const VkDeviceSize texels = VkDeviceSize(w) * h;
  const VkDeviceSize bytes = texels * 4 + (depth ? texels : 0);
  if (g_readback.size < bytes) {
    drop_buffer(&g_readback);
    g_readback = make_buffer(bytes > (1u << 20) ? bytes : (1u << 20),
                             VK_BUFFER_USAGE_TRANSFER_DST_BIT, Mem::kReadback);
  }
  end_pass();
  const VkCommandBuffer c = cmd();
  transition(c, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT, false);
  im->used = serial();
  VkBufferImageCopy copy[2] = {};
  copy[0].imageSubresource = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                       : VK_IMAGE_ASPECT_COLOR_BIT),
                              a.level, 0, 1};
  copy[0].imageOffset = {int32_t(x0), int32_t(flip ? ih - y1 : y0), 0};
  copy[0].imageExtent = {w, h, 1};
  copy[1] = copy[0];
  copy[1].bufferOffset = texels * 4;
  copy[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
  vk.vkCmdCopyImageToBuffer(c, im->handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_readback.handle,
                            depth ? 2 : 1, copy);
  VkMemoryBarrier2 host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
  host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
  host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
  VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dep.memoryBarrierCount = 1, dep.pMemoryBarriers = &host;
  vk.vkCmdPipelineBarrier2(c, &dep);
  finish();
  VkMappedMemoryRange range = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
  range.memory = g_readback.mem.memory;
  range.offset = g_readback.mem.offset, range.size = g_readback.mem.size;
  check(vk.vkInvalidateMappedMemoryRanges(dev.device, 1, &range), "vkInvalidateMappedMemoryRanges");
  const size_t row = ctx.pack.row_length > 0 ? size_t(ctx.pack.row_length) : size_t(width);
  const size_t align = size_t(ctx.pack.alignment);
  const size_t stride = (row * 4 + align - 1) / align * align;
  uint8_t* out = static_cast<uint8_t*>(pixels) + size_t(y0 - y) * stride + size_t(x0 - x) * 4;
  const uint8_t* from = g_readback.mem.mapped;
  const uint8_t* stencil = from + texels * 4;
  for (uint32_t r = 0; r < h; ++r) {
    if (!depth) {
      memcpy(out + r * stride, from + size_t(flip ? h - 1 - r : r) * w * 4, size_t(w) * 4);
      continue;
    }
    for (uint32_t k = 0; k < w; ++k) {
      uint32_t d;
      memcpy(&d, from + (size_t(r) * w + k) * 4, 4);
      const uint32_t word = d << 8 | stencil[size_t(r) * w + k];
      memcpy(out + r * stride + size_t(k) * 4, &word, 4);
    }
  }
}
