// What draw-once (once.h) needs of the targets (targets.h): which bytes GL still owes memory, and
// one buffer given another's content in GL.
#include <GLES3/gl32.h>
#include <string.h>

#include <utility>

#include "glcompat.h"
#include "profile.h"
#include "targets.h"

namespace targets {
namespace {

bool overlap(uint64_t a, uint64_t a_size, uint64_t b, uint64_t b_size) {
  return a < b + b_size && b < a + a_size;
}

}  // namespace

bool Targets::pending(uint32_t addr, uint32_t size) const {
  for (const Surface& u : surf_)
    if (u.held && (u.unwritten || u.changed) &&
        overlap(addr, size, u.addr, uint64_t(u.width) * u.height * 4))
      return true;
  for (const Output& o : output_)
    if (o.owed && overlap(addr, size, o.addr, o.bytes)) return true;
  for (const Copy& c : copy_) {
    if (!c.owed || !overlap(addr, size, c.addr, c.bytes)) continue;
    // Its rows of tiles only: the gaps between them are not written (write_copy()).
    for (uint32_t row = 0; row < c.height / 8; ++row)
      if (overlap(addr, size, uint64_t(c.addr) + uint64_t(row) * c.stride, uint64_t(c.width) * 32))
        return true;
  }
  return false;
}

bool Targets::passed_over(const pica::Gpu& gpu) {
  pica::Framebuffer fb;
  if (pica::framebuffer(gpu, &fb) != pica::kNumRegs) return true;
  const uint32_t at[2] = {fb.colour_addr, fb.depth_addr};
  for (int b = 0; b < 2; ++b)
    for (int u = 0; u < kSurfaces; ++u) {
      Surface& x = surf_[u];
      if (!x.held || x.aside || !x.unwritten || x.depth != (b == 1) || x.addr != at[b] ||
          x.width != fb.width || x.height != fb.height)
        continue;
      bool same_partner = false;
      for (const Set& s : set_)
        same_partner |= s.held && s.made == x.pair && surf(s, 1 - b).addr == at[1 - b];
      if (same_partner) continue;
      held();  // the pipeline's held draws first (before_gl)
      gl_failure_ = stop_case_ = nullptr;
      Entry entry(*this, "passed over");
      const int keep[2] = {u, u};
      if (!set_aside(u, keep, nullptr, "draw left out")) return false;
      x.pair = 0;
    }
  return true;
}

bool Targets::mirror(bool depth, uint32_t from, uint32_t to, uint32_t width, uint32_t height,
                     bool swap, bool* by_memory) {
  held();  // the pipeline's held draws first (before_gl)
  gl_failure_ = stop_case_ = nullptr;
  *by_memory = false;
  Entry entry(*this, "mirror");
  const uint32_t bytes = width * height * 4;
  const auto find = [&](uint32_t addr) {
    for (int u = 0; u < kSurfaces; ++u) {
      const Surface& x = surf_[u];
      if (x.held && !x.aside && x.depth == depth && x.addr == addr && x.width == width &&
          x.height == height)
        return u;
    }
    return -1;
  };
  const int a = find(from);
  if (a < 0) {  // GL holds no such buffer: the bytes are memory's, after a sync
    uint8_t* src = memory(from, bytes);
    uint8_t* dst = memory(to, bytes);
    if (src == nullptr || dst == nullptr) return false;
    asked_by("draw-once source (GL holds none)");
    if (!sync(from, bytes, false)) return false;
    asked_by("draw-once destination (GL holds no source)");
    if (!sync(to, bytes, true)) return false;
    memcpy(dst, src, bytes);
    if (watcher_ != nullptr) watcher_->written(to, bytes);
    *by_memory = true;
    return true;
  }
  // What `to` holds is superseded; anything else in GL over its bytes goes to memory first.
  int b = find(to);
  if (b >= 0) surf_[b].unwritten = surf_[b].changed = false;
  bool other = false;
  for (int u = 0; u < kSurfaces; ++u) {
    const Surface& x = surf_[u];
    if (u == b || !x.held || !overlap(to, bytes, x.addr, uint64_t(x.width) * x.height * 4)) continue;
    if (x.aside && x.depth == depth && x.addr == to && x.width == width && x.height == height)
      release(u);
    else
      other = true;
  }
  for (const Output& o : output_) other |= o.owed && overlap(to, bytes, o.addr, o.bytes);
  for (const Copy& c : copy_) other |= c.owed && overlap(to, bytes, c.addr, c.bytes);
  if (other) {
    asked_by("draw-once over other bytes in GL");
    if (!sync(to, bytes, true)) return false;
    b = find(to);
  }
  if (b < 0) {
    for (int u = 0; u < kSurfaces; ++u) {
      if (u == a) continue;
      if (!surf_[u].held) {
        b = u;
        break;
      }
      if (b < 0 || surf_[u].used < surf_[b].used) b = u;
    }
    Surface& x = surf_[b];
    if (x.held) {
      if (!write_back(x)) return false;
      drop(b, profile::kLoadEvict);
    }
    GLint was = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
    allocate(x, depth, surf_[a].gw, surf_[a].gh);
    glBindTexture(GL_TEXTURE_2D, GLuint(was));
    x.addr = to, x.width = width, x.height = height, x.scale = surf_[a].scale;
    x.pair = 0;
    x.drop = -1;
  }
  Surface& s = surf_[a];
  Surface& d = surf_[b];
  if (swap) {
    std::swap(s.texture, d.texture);
    std::swap(s.one_value, d.one_value);
    std::swap(s.value, d.value);
    std::swap(s.content, d.content);
    std::swap(s.due, d.due);
    std::swap(s.stencil, d.stencil);
    // The framebuffer objects attach them again at their next bind.
    for (Set& p : set_)
      if (p.surf[0] == a || p.surf[1] == a || p.surf[0] == b || p.surf[1] == b) {
        p.held = false;
        p.attached[0] = p.attached[1] = 0;
      }
    s.unwritten = false;  // the event that follows writes all of it
  } else {
    d.one_value = s.one_value, d.value = s.value;
    d.content = s.content;
    d.stencil = s.stencil;
    d.due = s.due;  // a buffer that is due a clear: so is its mirror, and nothing is copied
    if (!s.due) {
      glcompat::copy_image_sub_data(s.texture, GL_TEXTURE_2D, 0, 0, 0, 0, d.texture, GL_TEXTURE_2D,
                                    0, 0, 0, 0, int32_t(s.gw), int32_t(s.gh), 1);
      profile::record(profile::kGlCopies, "%s draw-once mirror %ux%u", depth ? "depth" : "colour",
                      s.gw, s.gh);
    }
  }
  d.held = d.unwritten = true;
  d.changed = d.aside = false;
  d.used = s.used;
  if (gl_ok()) return true;
  gl_failure_ = "giving a buffer another's content failed in GL";
  return false;
}

}  // namespace targets
