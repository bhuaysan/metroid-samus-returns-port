// The replay's textures (textures.h).
#include "textures.h"

#include <GLES3/gl32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

#include "glcompat.h"
#include "profile.h"
#include "texture.h"

namespace textures {
namespace {

// GPUREG_TEXUNITi_PARAM's wraps as GL's (texunit.h): 0 clamp to edge, 2 repeat, 3 mirrored,
// and 1 clamp to border where the context has it, else clamp to edge for the shader fallback
// (texunit_glsl()).
// ASSUMPTION: linear filtering at the edge blends with the border colour as GL does; flips if a 3DS frame's edge texels differ from Azahar's.
GLint wrap(uint8_t w, bool border_clamp) {
  return w == pica::kWrapRepeat     ? GL_REPEAT
         : w == pica::kWrapMirror   ? GL_MIRRORED_REPEAT
         : w == pica::kWrapBorder && border_clamp ? GL_CLAMP_TO_BORDER
                                                   : GL_CLAMP_TO_EDGE;
}

// Decodes level after level into a new GL texture; false (nothing kept) when texture_decode()
// refuses one, with *bad set, or when GL fails. With `gl_ns` (profile::tex_slow_ns), adds the GL
// calls' time to *gl_ns (the texture's creation, glGenTextures to glTexStorage2D and its
// parameters, also to *storage_ns) and the decode's (with the rows' reversal) to *decode_ns.
bool upload(const pica::TexUnit& t, const uint8_t* src, GLuint* texture, bool* bad,
            uint64_t* decode_ns = nullptr, uint64_t* gl_ns = nullptr,
            uint64_t* storage_ns = nullptr) {
  const auto now = [&]() { return gl_ns != nullptr ? profile::now_ns() : 0; };
  *bad = false;
  uint8_t* rgba = static_cast<uint8_t*>(malloc(size_t(t.width) * t.height * 4));
  uint8_t* row = static_cast<uint8_t*>(malloc(size_t(t.width) * 4));
  if (rgba == nullptr || row == nullptr) {
    free(rgba);
    free(row);
    return false;
  }
  uint64_t t0 = now();
  glGenTextures(1, texture);
  glBindTexture(GL_TEXTURE_2D, *texture);
  glTexStorage2D(GL_TEXTURE_2D, GLsizei(t.levels), GL_RGBA8, GLsizei(t.width), GLsizei(t.height));
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(t.levels - 1));
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  uint64_t t1 = now();
  if (gl_ns != nullptr) *gl_ns += t1 - t0, *storage_ns += t1 - t0;
  size_t at = 0;
  bool ok = true;
  for (uint32_t l = 0; ok && l < t.levels; ++l) {
    const uint32_t w = t.width >> l, h = t.height >> l;
    const size_t bytes = pica::texture_bytes(t.format, w, h);
    if (pica::texture_decode(t.format, w, h, src + at, t.bytes - at, rgba) !=
        pica::TexResult::kOk) {
      *bad = true;
      ok = false;
      break;
    }
    // Row 0 of the decoded image is the first row in memory; GL's first row is t = 0, which is
    // the last row in memory, so the rows are reversed.
    // ASSUMPTION: GL's t = 0 is the last row in memory; flips if a textured draw shows the picture
    // mirrored vertically (a sampler that counts rows from memory row 0 would remove the reversal).
    const size_t stride = size_t(w) * 4;
    for (uint32_t y = 0; y < h / 2; ++y) {
      memcpy(row, rgba + y * stride, stride);
      memcpy(rgba + y * stride, rgba + (h - 1 - y) * stride, stride);
      memcpy(rgba + (h - 1 - y) * stride, row, stride);
    }
    t0 = now();
    if (decode_ns != nullptr) *decode_ns += t0 - t1;
    glTexSubImage2D(GL_TEXTURE_2D, GLint(l), 0, 0, GLsizei(w), GLsizei(h), GL_RGBA,
                    GL_UNSIGNED_BYTE, rgba);
    t1 = now();
    if (gl_ns != nullptr) *gl_ns += t1 - t0;
    at += bytes;
  }
  free(rgba);
  free(row);
  t0 = now();
  if (ok) ok = glGetError() == GL_NO_ERROR;
  if (!ok) glDeleteTextures(1, texture);
  if (gl_ns != nullptr) *gl_ns += now() - t0;
  return ok;
}

double ms(const timeval& a, const timeval& b) {
  return double(b.tv_sec - a.tv_sec) * 1e3 + double(b.tv_usec - a.tv_usec) / 1e3;
}

}  // namespace

Cache::~Cache() {
  for (uint32_t i = 0; i < n_; ++i) glDeleteTextures(1, &entries_[i].texture);
  if (samplers_[0] != 0) glDeleteSamplers(3, samplers_);
  free(entries_);
}

int Cache::find(const pica::TexUnit& t) const {
  for (uint32_t i = 0; i < n_; ++i) {
    const Entry& e = entries_[i];
    if (e.addr == t.addr && e.format == t.format && e.width == t.width && e.height == t.height &&
        e.levels == t.levels)
      return int(i);
  }
  return -1;
}

bool Cache::may_hold(uint32_t addr, uint32_t size) const {
  if (n_ == 0) return false;
  if (size == 0) return true;  // the scan's own answer
  const uint64_t last = (uint64_t(addr) + size - 1) >> kPageShift;
  for (uint64_t p = addr >> kPageShift; p <= last; ++p)
    if (pages_[p % kPages] != 0) return true;
  return false;
}

void Cache::count_pages(const Entry& e, int by) {
  if (e.bytes == 0) return;
  const uint64_t last = (uint64_t(e.addr) + e.bytes - 1) >> kPageShift;
  for (uint64_t p = e.addr >> kPageShift; p <= last; ++p) {
    uint8_t& count = pages_[p % kPages];
    if (count != UINT8_MAX) count = uint8_t(count + by);
  }
}

bool Cache::copy_due(const pica::TexUnit& t) const {
  if (targets_ == nullptr) return false;
  targets::Targets::HeldCopy c[targets::Targets::kCopies];
  const int n = targets_->copies_in(t, c, targets::Targets::kCopies);
  const int i = find(t);
  return n > 0 && (i < 0 || c[n - 1].made > entries_[i].copied);
}

uint32_t Cache::bind(uint32_t n, const pica::TexUnit& t, const uint8_t* src, calls::Log& gl) {
  GLuint texture = 0;
  int at = find(t);
  if (at >= 0) texture = entries_[at].texture;
  if (texture == 0) {
    bool bad;
    profile::Scope scope(profile::kTexUpload);  // a miss's decode and upload
    // upload() binds the new texture on the active unit; that is unit n, which gets it below
    // anyway. On unit 0 it replaced the texture a draw had just bound there for unit 0.
    // profile.h's TexMiss: a slow miss's parts, its thread's rusage and the memory counters
    // around it; nothing while tex_slow_ns is 0.
    const bool watch = profile::tex_slow_ns != 0;
    profile::TexMiss m;
    rusage r0;
    uint64_t start = 0;
    if (watch) {
      memset(&m, 0, sizeof m);
      if (profile::tex_mem_each) profile::memstat_read(&m.before);
      getrusage(RUSAGE_THREAD, &r0);
      start = profile::now_ns();
    }
    glActiveTexture(GL_TEXTURE0 + n);
    const bool uploaded =
        watch ? upload(t, src, &texture, &bad, &m.decode_ns, &m.gl_ns, &m.storage_ns)
              : upload(t, src, &texture, &bad);
    glActiveTexture(GL_TEXTURE0);
    if (watch && (m.total_ns = profile::now_ns() - start) >= profile::tex_slow_ns) {
      rusage r;
      getrusage(RUSAGE_THREAD, &r);
      m.addr = t.addr, m.format = t.format, m.width = t.width, m.height = t.height;
      m.levels = t.levels, m.bytes = t.bytes;
      m.minflt = r.ru_minflt - r0.ru_minflt, m.majflt = r.ru_majflt - r0.ru_majflt;
      m.nvcsw = r.ru_nvcsw - r0.ru_nvcsw, m.nivcsw = r.ru_nivcsw - r0.ru_nivcsw;
      m.user_ms = ms(r0.ru_utime, r.ru_utime), m.sys_ms = ms(r0.ru_stime, r.ru_stime);
      m.mem_each = profile::tex_mem_each;
      if (!m.mem_each) m.before = profile::tex_mem_marked();
      profile::memstat_read(&m.after);
      if (profile::tex_slow_n < profile::kTexSlowMax) profile::tex_slow[profile::tex_slow_n++] = m;
      else ++profile::tex_slow_lost;
    }
    if (!uploaded) return bad ? pica::texunit_reg(n, 4) : 0x111;
    ++decodes_;
    if (n_ == cap_) {
      cap_ = cap_ ? 2 * cap_ : 16;
      entries_ = static_cast<Entry*>(realloc(entries_, cap_ * sizeof *entries_));
      if (entries_ == nullptr) abort();
    }
    at = int(n_);
    entries_[n_++] = {t.addr, t.bytes, t.format, t.width, t.height, t.levels, texture, 0};
    count_pages(entries_[at], 1);
  }
  // The copies held in GL in its image, oldest first, each made since the last one it took. What
  // memory holds under them is older than they are; what it holds around them is what was loaded.
  if (targets_ != nullptr) {
    targets::Targets::HeldCopy c[targets::Targets::kCopies];
    const int k = targets_->copies_in(t, c, targets::Targets::kCopies);
    Entry& e = entries_[at];
    for (int i = 0; i < k; ++i) {
      if (c[i].made <= e.copied) continue;
      glcompat::copy_image_sub_data(c[i].texture, GL_TEXTURE_2D, 0, 0, 0, 0, e.texture,
                                    GL_TEXTURE_2D, 0, GLint(c[i].x), GLint(c[i].y), 0,
                                    GLsizei(c[i].width), GLsizei(c[i].height), 1);
      profile::record(profile::kGlCopies, "held copy into a texture %ux%u", c[i].width,
                      c[i].height);
      e.copied = c[i].made;
      ++copies_;
    }
  }
  if (samplers_[0] == 0) glGenSamplers(3, samplers_);
  const GLuint s = samplers_[n];
  // The PICA's filters as GL's: the minification filter with the mipmap filter, which only acts
  // between the levels the texture has.
  const GLint min = t.min_linear
                        ? (t.mip_linear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST)
                        : (t.mip_linear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
  const bool border_clamp = glcompat::border_clamp();
  // The sampler's parameters are sent only when they differ from those it was sent last; the
  // samplers are this cache's own objects, set nowhere else. A border colour change is sampler
  // state even when the context has no GL border clamp: the shader fallback's uniform uses it
  // (texunit_glsl()) and sampler_calls_ reports the change like the other parameters.
  Sampler want = {};
  want.min = min;
  want.mag = t.mag_linear ? GL_LINEAR : GL_NEAREST;
  want.wrap_s = GLint(wrap(t.wrap_s, border_clamp));
  want.wrap_t = GLint(wrap(t.wrap_t, border_clamp));
  want.min_lod = float(t.min_level);
  want.max_lod = float(t.levels - 1);
  memcpy(want.border, t.border_colour, sizeof want.border);
  want.set = true;
  Sampler& had = sampled_[n];
  const bool border_changed =
      !had.set || memcmp(had.border, want.border, sizeof want.border) != 0;
  if (!had.set || had.min != want.min) gl.sampler_parameteri(s, GL_TEXTURE_MIN_FILTER, want.min);
  if (!had.set || had.mag != want.mag) gl.sampler_parameteri(s, GL_TEXTURE_MAG_FILTER, want.mag);
  if (!had.set || had.wrap_s != want.wrap_s) gl.sampler_parameteri(s, GL_TEXTURE_WRAP_S, want.wrap_s);
  if (!had.set || had.wrap_t != want.wrap_t) gl.sampler_parameteri(s, GL_TEXTURE_WRAP_T, want.wrap_t);
  if (!had.set || had.min_lod != want.min_lod)
    gl.sampler_parameterf(s, GL_TEXTURE_MIN_LOD, want.min_lod);
  if (!had.set || had.max_lod != want.max_lod)
    gl.sampler_parameterf(s, GL_TEXTURE_MAX_LOD, want.max_lod);
  if (border_changed && border_clamp)
    gl.sampler_parameterfv(s, GL_TEXTURE_BORDER_COLOR, want.border);
  if (!had.set || had.min != want.min || had.mag != want.mag || had.wrap_s != want.wrap_s ||
      had.wrap_t != want.wrap_t || had.min_lod != want.min_lod || had.max_lod != want.max_lod ||
      border_changed)
    ++sampler_calls_;
  had = want;
  bound_[n] = texture;
  gl.active_texture(GL_TEXTURE0 + n);
  gl.bind_texture(GL_TEXTURE_2D, texture);
  gl.bind_sampler(n, s);
  gl.active_texture(GL_TEXTURE0);
  return glGetError() == GL_NO_ERROR ? pica::kNumRegs : 0x111;
}

bool Cache::made_from(uint32_t addr, uint32_t size) const {
  if (!may_hold(addr, size)) return false;
  const uint64_t end = uint64_t(addr) + size;
  for (uint32_t i = 0; i < n_; ++i)
    if (addr < uint64_t(entries_[i].addr) + entries_[i].bytes && entries_[i].addr < end) return true;
  return false;
}

void Cache::written(uint32_t addr, uint32_t size) {
  if (!may_hold(addr, size)) return;
  const uint64_t end = uint64_t(addr) + size;
  for (uint32_t i = 0; i < n_;) {
    const Entry& e = entries_[i];
    if (addr < uint64_t(e.addr) + e.bytes && e.addr < end) {
      glDeleteTextures(1, &e.texture);
      count_pages(e, -1);
      entries_[i] = entries_[--n_];
    } else {
      ++i;
    }
  }
}

void set_uniforms(uint32_t program, uint32_t units, const float bias[3]) {
  char name[24];
  for (uint32_t n = 0; n < 3; ++n) {
    if (!(units >> n & 1)) continue;
    snprintf(name, sizeof name, "pica_sampler%u", n);
    glUniform1i(glGetUniformLocation(program, name), GLint(n));
  }
  glUniform1fv(glGetUniformLocation(program, "pica_bias"), 3, bias);
}

}  // namespace textures
