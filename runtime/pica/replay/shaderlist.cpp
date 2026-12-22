// The program list (shaderlist.h).
//
// RomFS and SHBIN format facts are from the pages listed in docs/reference/SOURCES.md; the
// material layouts and enum tables below are ASSUMPTIONs where they stand, because no saved page
// or site in this game confirms them yet.
#include "shaderlist.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "texunit.h"

namespace shaderlist {

namespace {

uint64_t fnv(const void* p, size_t bytes) {
  uint64_t h = 0xCBF29CE484222325u;
  for (size_t b = 0; b < bytes; ++b) h = (h ^ static_cast<const uint8_t*>(p)[b]) * 0x100000001B3u;
  return h;
}

void say(char* out, size_t size, const char* fmt, ...) {
  if (out == nullptr || size == 0) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(out, size, fmt, ap);
  va_end(ap);
}

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return le32(p) | uint64_t(le32(p + 4)) << 32; }

// One RomFS file, read through pread in a window that grows to the largest read asked for: the
// decode reads small fields close together (the ZAR tables, a room's commands, a model's
// materials), so most reads hit the window.
class View {
 public:
  View() = default;
  View(const View&) = delete;
  View& operator=(const View&) = delete;
  ~View() { free(buf_); }
  void open(int fd, uint64_t at, uint64_t size) {
    fd_ = fd, at_ = at, size_ = size, from_ = 0, have_ = 0;
  }
  uint64_t size() const { return size_; }
  // Bytes [off, off + n) of the file, valid until the next call; nullptr when past its end or
  // when the read fails.
  const uint8_t* at(uint64_t off, uint64_t n) {
    if (off > size_ || n > size_ - off) return nullptr;
    if (off >= from_ && off + n <= from_ + have_) return buf_ + (off - from_);
    uint64_t want = n > kWindow ? n : kWindow;
    if (want > size_ - off) want = size_ - off;
    if (want > cap_) {
      uint8_t* b = static_cast<uint8_t*>(realloc(buf_, want));
      if (b == nullptr) return nullptr;
      buf_ = b, cap_ = want;
    }
    uint64_t got = 0;
    while (got < want) {
      const ssize_t r = pread(fd_, buf_ + got, want - got, off_t(at_ + off + got));
      if (r <= 0) break;
      got += uint64_t(r);
    }
    from_ = off, have_ = got;
    return got >= n ? buf_ : nullptr;
  }

 private:
  static constexpr uint64_t kWindow = 64 * 1024;
  int fd_ = -1;
  uint64_t at_ = 0, size_ = 0, from_ = 0, have_ = 0, cap_ = 0;
  uint8_t* buf_ = nullptr;
};

// A UTF-16LE name of `bytes` bytes as UTF-8 into `out` (always terminated; a name too long is
// cut at a character). An unpaired surrogate becomes U+FFFD.
void utf8_of(const uint8_t* p, uint32_t bytes, char* out, size_t size) {
  size_t o = 0;
  for (uint32_t i = 0; i + 1 < bytes; i += 2) {
    uint32_t cp = le16(p + i);
    if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < bytes && le16(p + i + 2) >= 0xDC00 &&
        le16(p + i + 2) < 0xE000) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (le16(p + i + 2) - 0xDC00);
      i += 2;
    } else if (cp >= 0xD800 && cp < 0xE000) {
      cp = 0xFFFD;
    }
    char e[4];
    size_t k = 0;
    if (cp < 0x80) e[k++] = char(cp);
    else if (cp < 0x800) e[k++] = char(0xC0 | cp >> 6), e[k++] = char(0x80 | (cp & 0x3F));
    else if (cp < 0x10000)
      e[k++] = char(0xE0 | cp >> 12), e[k++] = char(0x80 | (cp >> 6 & 0x3F)),
      e[k++] = char(0x80 | (cp & 0x3F));
    else
      e[k++] = char(0xF0 | cp >> 18), e[k++] = char(0x80 | (cp >> 12 & 0x3F)),
      e[k++] = char(0x80 | (cp >> 6 & 0x3F)), e[k++] = char(0x80 | (cp & 0x3F));
    if (o + k >= size) break;
    memcpy(out + o, e, k);
    o += k;
  }
  out[o] = 0;
}

bool ends_with(const char* s, const char* tail) {
  const size_t a = strlen(s), b = strlen(tail);
  return a >= b && strcmp(s + a - b, tail) == 0;
}

// --- the RomFS (https://www.3dbrew.org/wiki/RomFS, listed in docs/reference/SOURCES.md: the
// level-3 header's ten u32, the directory and file metadata entries) ----------------------------
using FileFn = bool (*)(void* ctx, const char* path, uint64_t offset, uint64_t size);

struct Tree {
  const RomFs* fs;
  uint8_t* dm;
  uint8_t* fm;
  uint32_t dm_size, fm_size;
  uint64_t data;
  FileFn fn;
  void* ctx;
  uint32_t steps;  // entries visited: more than the tables can hold is a cycle
  char* err;
  size_t err_size;
};

bool read_at(const RomFs& fs, uint64_t off, void* out, uint64_t n) {
  if (off > fs.size || n > fs.size - off) return false;
  uint64_t got = 0;
  while (got < n) {
    const ssize_t r = pread(fs.fd, static_cast<uint8_t*>(out) + got, n - got,
                            off_t(fs.base + off + got));
    if (r <= 0) return false;
    got += uint64_t(r);
  }
  return true;
}

// Directory `dr`'s files, then its subdirectories, each with its path: the root is "/", a
// directory "<parent><name>/".
bool walk_dir(Tree& t, uint32_t dr, const char* prefix, uint32_t depth) {
  if (depth > 64 || uint64_t(dr) + 0x18 > t.dm_size)
    return say(t.err, t.err_size, "RomFS directory entry 0x%x outside its table", dr), false;
  const uint8_t* d = t.dm + dr;
  const uint32_t nl = le32(d + 0x14);
  if (uint64_t(dr) + 0x18 + nl > t.dm_size)
    return say(t.err, t.err_size, "RomFS directory name at 0x%x outside its table", dr), false;
  char full[1024];
  if (dr == 0) {
    snprintf(full, sizeof full, "/");
  } else {
    char name[512];
    utf8_of(d + 0x18, nl, name, sizeof name);
    snprintf(full, sizeof full, "%s%s/", prefix, name);
  }
  for (uint32_t x = le32(d + 0xC); x != 0xFFFFFFFFu;) {
    if (++t.steps > t.dm_size + t.fm_size || uint64_t(x) + 0x20 > t.fm_size)
      return say(t.err, t.err_size, "RomFS file entry 0x%x outside its table", x), false;
    const uint8_t* f = t.fm + x;
    const uint32_t fl = le32(f + 0x1C);
    if (uint64_t(x) + 0x20 + fl > t.fm_size)
      return say(t.err, t.err_size, "RomFS file name at 0x%x outside its table", x), false;
    char name[512], path[1600];
    utf8_of(f + 0x20, fl, name, sizeof name);
    snprintf(path, sizeof path, "%s%s", full, name);
    if (!t.fn(t.ctx, path, t.data + le64(f + 0x8), le64(f + 0x10))) return false;
    x = le32(f + 0x4);
  }
  for (uint32_t c = le32(d + 0x8); c != 0xFFFFFFFFu;) {
    if (++t.steps > t.dm_size + t.fm_size || uint64_t(c) + 0x18 > t.dm_size)
      return say(t.err, t.err_size, "RomFS directory entry 0x%x outside its table", c), false;
    if (!walk_dir(t, c, full, depth + 1)) return false;
    c = le32(t.dm + c + 0x4);
  }
  return true;
}

bool each_file(const RomFs& fs, FileFn fn, void* ctx, char* err, size_t err_size) {
  uint8_t h[0x28];
  if (!read_at(fs, 0, h, sizeof h))
    return say(err, err_size, "the RomFS header cannot be read"), false;
  Tree t = {&fs, nullptr, nullptr, le32(h + 0x10), le32(h + 0x20), le32(h + 0x24), fn, ctx, 0,
            err, err_size};
  bool ok = false;
  t.dm = static_cast<uint8_t*>(malloc(t.dm_size + 1u));
  t.fm = static_cast<uint8_t*>(malloc(t.fm_size + 1u));
  if (t.dm == nullptr || t.fm == nullptr) say(err, err_size, "no memory for the RomFS tables");
  else if (!read_at(fs, le32(h + 0xC), t.dm, t.dm_size) || !read_at(fs, le32(h + 0x1C), t.fm, t.fm_size))
    say(err, err_size, "the RomFS tables cannot be read");
  else ok = walk_dir(t, 0, "", 0);
  free(t.dm);
  free(t.fm);
  return ok;
}

// --- the decode ---------------------------------------------------------------------------------
// ASSUMPTION: the material and combiner layouts decoded below, and their enum tables, are this
// title's; no saved page or site in this game confirms them, so flips if a material of this
// game's RomFS decodes differently or a draw meets a program the list misses.
// The enum tables, first equal entry wins.
constexpr uint16_t kSources[] = {0x8577, 0x6210, 0x6211, 0x84C0, 0x84C1, 0x84C2, 0x84C3, 0x8577,
                                 0x8577, 0x8577, 0x8577, 0x8577, 0x8577, 0x8579, 0x8576,
                                 0x8578};                                           // source enum
constexpr uint16_t kOpsRgb[] = {0x300, 0x301, 0x302,  0x303,  0x8580, 0x8583, 0x300,
                                0x300, 0x8581, 0x8584, 0x300, 0x300, 0x8582, 0x8585};  // RGB operand enum
constexpr uint16_t kOpsAlpha[] = {0x302, 0x303, 0x8580, 0x8583,
                                  0x8581, 0x8584, 0x8582, 0x8585};                  // alpha operand enum
constexpr uint16_t kCombineRgb[] = {0x1E01, 0x2100, 0x104,  0x8574, 0x8575,
                                    0x84E7, 0x86AE, 0x86AF, 0x6401, 0x6402};        // RGB combine enum
constexpr uint16_t kCombineAlpha[] = {0x1E01, 0x2100, 0x104,  0x8574, 0x8575,
                                      0x84E7, 0x1E01, 0x86AF, 0x6401, 0x6402};      // alpha combine enum
constexpr uint16_t kBlendFactors[] = {0x0,    0x1,    0x300,  0x301, 0x306, 0x307,
                                      0x302,  0x303,  0x304,  0x305, 0x8001, 0x8002,
                                      0x8003, 0x8004, 0x308,  0x0};  // blend factor enum
constexpr uint16_t kBlendEqs[] = {0x8006, 0x800A, 0x800B, 0x8007, 0x8008, 0x0};  // blend equation enum
constexpr uint16_t kCompares[] = {0x200, 0x207, 0x202, 0x205,
                                  0x201, 0x203, 0x204, 0x206};                      // compare enum
constexpr uint16_t kNoBuffer = 0x8579;  // an input equal to it is the previous buffer
constexpr uint32_t kInv255 = 0x3B808081;  // 1/255 as float
constexpr uint64_t kMatSize = 0x15C, kRecSize = 0x28;

// A decode that cannot go on: the row's reason.
struct Why {
  char text[160];
  bool set;
};

template <size_t N>
bool look(const uint16_t (&table)[N], uint16_t value, const char* site, uint32_t* index, Why* why) {
  for (uint32_t i = 0; i < N; ++i)
    if (table[i] == value) return *index = i, true;
  say(why->text, sizeof why->text, "enum 0x%04x not in the table of %s", value, site);
  return why->set = true, false;
}

// Float to u32: toward zero, NaN and negatives 0, saturating.
uint32_t vcvt_u32(float x) {
  if (!(x > 0.0f)) return 0;
  if (x >= 4294967296.0f) return 0xFFFFFFFFu;
  return uint32_t(x);
}

// A model: its bytes run from `at` to the end of its file, read by offset, no size.
struct Model {
  View* v;
  uint64_t at;
  uint64_t size() const { return at <= v->size() ? v->size() - at : 0; }
  const uint8_t* bytes(uint64_t off, uint64_t n, Why* why) const {
    const uint8_t* p = off <= size() && n <= size() - off ? v->at(at + off, n) : nullptr;
    if (p == nullptr) {
      say(why->text, sizeof why->text, "read past the model at +0x%llx", (unsigned long long)off);
      why->set = true;
    }
    return p;
  }
};

// SOURCE, OPERAND, COMBINER, SCALE of one combiner record (ASSUMPTION above): a record holds
// u16 GL-style enums: +0x0/+0x2 the combine modes, +0x4/+0x6 the scales (1, 2, 4 -> 0, 1, 2,
// else 0), +0x8/+0xA the buffer inputs, +0xC the three RGB sources and +0x18 the alpha ones,
// +0x12/+0x1E the RGB and alpha operands. A value in no entry makes the game read past its
// table (undefined): UNDECODED.
bool stage_words(const uint8_t* rec, uint32_t out[4], Why* why) {
  auto g = [rec](uint32_t k) { return le16(rec + 2 * k); };
  uint32_t src = 0, op = 0, x = 0;
  for (uint32_t j = 0; j < 3; ++j) {
    if (!look(kSources, g(6 + j), "source", &x, why)) return false;
    src |= x << (4 * j);
    if (!look(kSources, g(12 + j), "source", &x, why)) return false;
    src |= x << (16 + 4 * j);
    if (!look(kOpsRgb, g(9 + j), "rgb operand", &x, why)) return false;
    op |= x << (4 * j);
    if (!look(kOpsAlpha, g(15 + j), "alpha operand", &x, why)) return false;
    op |= x << (12 + 4 * j);
  }
  uint32_t rgb = 0, alpha = 0;
  if (!look(kCombineRgb, g(0), "rgb combine", &rgb, why)) return false;
  if (!look(kCombineAlpha, g(1), "alpha combine", &alpha, why)) return false;
  auto scale = [](uint16_t s) { return s == 2 ? 1u : s == 4 ? 2u : 0u; };
  out[0] = src, out[1] = op, out[2] = rgb | alpha << 16, out[3] = scale(g(2)) | scale(g(3)) << 16;
  return true;
}

// ASSUMPTION: a lit material (byte +0x0 not 0) specifies its lighting in the same 0x15C
// material record, and no saved page or site in this game confirms these fields: +0xDC the
// normal map's texture unit (0x84C0 + n: CONFIG0 bits 22-23), +0xDE the bump mode (0x62C8
// none, 0x62C9 a normal map: bits 28-29 1), +0xE0 not 0: the normal is renormalized (bit 30
// 0), +0xEA not 0: clamp highlights (CONFIG0 bit 27), +0xEB not 0: the table D0 is on (CONFIG1
// bit 16 0), +0xF2 its input (0x62A0 the normal and the half vector: 0; 0x62A2 the normal and
// the view vector: 2), +0xF4 its scale, an f32. The rest of the lighting registers are
// LIGHTING_CONFIG0 (0x1C3), CONFIG1 (0x1C4), LUTINPUT_SELECT (0x1D1) and LUTINPUT_SCALE
// (0x1D2), as every lit draw has them (CONFIG0 bits 8-11 4 and bit 31, CONFIG1 0xFF7FFFFF).
// Other values of +0xDC, +0xDE, +0xF2 and +0xF4 are UNDECODED; flips if a lit material of
// this game decodes differently or a draw meets a program the list misses.
template <typename Put>
bool light_words(const uint8_t* m, Put put, Why* why) {
  const uint32_t unit = le16(m + 0xDC) - 0x84C0u, mode = le16(m + 0xDE) - 0x62C8u;
  const uint32_t input = le16(m + 0xF2);
  const bool d0 = m[0xEB] != 0;
  if (unit > 2 || mode > 1 ||
      (d0 && ((input != 0x62A0 && input != 0x62A2) || le32(m + 0xF4) != 0x3F800000u))) {
    say(why->text, sizeof why->text,
        "lighting: unit 0x%04x, bump mode 0x%04x, D0 %d of input 0x%04x, scale 0x%08x",
        le16(m + 0xDC), le16(m + 0xDE), d0, input, le32(m + 0xF4));
    return why->set = true, false;
  }
  uint32_t config0 = 0x80000400u | (m[0xEA] != 0 ? 1u << 27 : 0);
  if (mode == 1) config0 |= 1u << 28 | unit << 22 | (m[0xE0] != 0 ? 0 : 1u << 30);
  put(0x1C3, config0);
  put(0x1C4, d0 ? 0xFF7EFFFFu : 0xFF7FFFFFu);
  put(0x1D1, d0 ? input - 0x62A0 : 0);
  put(0x1D2, 0);
  return true;
}

// The words of material i of the chunk at `mats` (`m` its 0x15C bytes, `count` the chunk's
// material count), under the material ASSUMPTION above: byte +0x0 lighting on, the lighting
// fields of light_words(), stages from +0x120, combiner records after the materials, blend from
// +0x138..+0x158 and alpha test from +0x130..+0x132.
bool material_words(const Model& md, uint64_t mats, uint32_t count, const uint8_t* m,
                    bool override, Word* out, uint32_t* n, Why* why) {
  uint32_t k = 0;
  auto put = [&](uint32_t reg, uint32_t value) { out[k++] = {uint16_t(reg), value}; };
  const uint64_t recs = mats + 0xC + kMatSize * count;
  // LIGHTING_ENABLE0 (0x08F), LIGHTING_ENABLE1 (0x1C6): byte +0x0 zero gives (0, 1),
  // else (1, 0).
  const bool on = m[0] != 0;
  put(0x08F, on ? 1 : 0);
  put(0x1C6, on ? 0 : 1);
  if (on && !light_words(m, put, why)) return false;
  // Stages 0-5: stage i < the s32 at +0x120 takes record s16[+0x124 + 2i]; stage i >= the
  // count: SOURCE 0x0FFF0FFF (stage 0: 0), OPERAND 0, COMBINER 0, COLOR 0xFFFFFFFF, SCALE 0.
  // TEXENV_UPDATE_BUFFER (0x0E0) bits 8-11 (12-15): stage k's (1-4) RGB (alpha) buffer input
  // is not 0x8579, stage k >= the count 0.
  const int32_t stages = int32_t(le32(m + 0x120));
  uint32_t buf[2] = {0, 0};
  for (int32_t s = 0; s < 6; ++s) {
    const uint32_t reg = pica::texenv_reg(uint32_t(s));
    if (s < stages) {
      const int16_t idx = int16_t(le16(m + 0x124 + 2 * s));
      const uint64_t rec = recs + kRecSize * uint64_t(idx < 0 ? 0 : idx);
      const uint8_t* r = idx < 0 || rec + kRecSize > md.size() ? nullptr : md.v->at(md.at + rec, kRecSize);
      if (r == nullptr) {
        say(why->text, sizeof why->text, "stage %d's record %d is outside the model", s, idx);
        return why->set = true, false;
      }
      uint8_t copy[kRecSize];
      memcpy(copy, r, kRecSize);
      uint32_t w[4];
      if (!stage_words(copy, w, why)) return false;
      put(reg, w[0]), put(reg + 1, w[1]), put(reg + 2, w[2]), put(reg + 4, w[3]);
      if (s >= 1 && s <= 4) {
        buf[0] |= uint32_t(le16(copy + 0x8) != kNoBuffer) << (s - 1);
        buf[1] |= uint32_t(le16(copy + 0xA) != kNoBuffer) << (s - 1);
      }
    } else {
      put(reg, s ? 0x0FFF0FFFu : 0), put(reg + 1, 0), put(reg + 2, 0), put(reg + 3, 0xFFFFFFFFu);
      put(reg + 4, 0);
    }
  }
  put(0x0E0, buf[0] << 8 | buf[1] << 12);
  // COLOR_OPERATION (0x100) 0x00E40100: byte 1 = 1, bytes 0, 2, 3 from the mode 0x6030
  // (0, 0xE4, 0).
  put(0x100, 0x00E40100);
  // BLEND_FUNC (0x101), BLEND_COLOR (0x103): byte +0x138 == 1, else 0x01010000 and 0.
  // Under the override flag a blend-off material (byte 0) gets enable 1, sources 6, 1,
  // destinations 7, 0, equations 0, colour 0xFFFFFFFF; another byte leaves the parse's record
  // unset (UNDECODED).
  bool blend = m[0x138] == 1;
  if (override && m[0x138] == 0) {
    put(0x101, 0x01760000), put(0x103, 0xFFFFFFFFu);
    blend = true;
  } else if (override && !blend) {
    say(why->text, sizeof why->text,
        "override with blend byte %d: the parse leaves its record unset", m[0x138]);
    return why->set = true, false;
  } else if (blend) {
    // Equations +0x140 (RGB), +0x148 (alpha), sources +0x13C, +0x144, destinations +0x13E,
    // +0x146; BLEND_FUNC = eq | eq_a << 8 | src << 16 | dst << 20 | src_a << 24 | dst_a << 28.
    uint32_t e = 0, ea = 0, s = 0, d = 0, sa = 0, da = 0;
    if (!look(kBlendEqs, le16(m + 0x140), "blend equation", &e, why) ||
        !look(kBlendEqs, le16(m + 0x148), "blend equation", &ea, why) ||
        !look(kBlendFactors, le16(m + 0x13C), "blend factor", &s, why) ||
        !look(kBlendFactors, le16(m + 0x13E), "blend factor", &d, why) ||
        !look(kBlendFactors, le16(m + 0x144), "blend factor", &sa, why) ||
        !look(kBlendFactors, le16(m + 0x146), "blend factor", &da, why))
      return false;
    // BLEND_COLOR: bytes the f32 at +0x14C..+0x158 times 255, vcvt.u32 (toward zero, negative
    // 0), low byte. One single-precision product per statement (no fused multiply-add).
    uint32_t colour = 0;
    for (uint32_t c = 0; c < 4; ++c) {
      float v;
      memcpy(&v, m + 0x14C + 4 * c, 4);
      const float x = v * 255.0f;
      colour |= (vcvt_u32(x) & 0xFF) << (8 * c);
    }
    put(0x101, e | ea << 8 | s << 16 | d << 20 | sa << 24 | da << 28);
    put(0x103, colour);
  } else {
    put(0x101, 0x01010000), put(0x103, 0);
  }
  // FRAGOP_ALPHA_TEST (0x104): (s8 +0x130) | func(u16 +0x132) << 4 | ref << 8,
  // ref = vcvt.u32(0.5 + (u8 +0x131 * (1/255)) * 255); under the override the enable is 0.
  // Each step one rounding.
  float inv;
  memcpy(&inv, &kInv255, 4);
  const float a = float(m[0x131]) * inv;
  const float b = a * 255.0f;
  const float c = 0.5f + b;
  const uint32_t ref = vcvt_u32(c);
  const uint32_t enable = override ? 0 : uint32_t(int32_t(int8_t(m[0x130])));
  uint32_t func = 0;
  if (!look(kCompares, le16(m + 0x132), "compare", &func, why)) return false;
  put(0x104, enable | func << 4 | ref << 8);
  // COLORBUFFER_READ (0x112): 0xF when the blend is on, else 0 (full colour mask).
  // ASSUMPTION: the colour mask is full (0xF); flips if a draw writes a partial mask.
  put(0x112, blend ? 0xF : 0);
  *n = k;
  return true;
}

// The walk's state: the row visitor, the counts, and the models of the file at hand.
struct Walk {
  Visit visit;
  void* ctx;
  Counts* counts;
  View view;
  uint8_t* mats = nullptr;  // a model's material chunk, copied (the view's window moves)
  uint64_t mats_cap = 0;
  struct Named {
    uint64_t at;
    char name[300];
  };
  Named* models = nullptr;
  uint32_t nmodels = 0, capmodels = 0;
  bool oom = false;
};

void row(Walk& w, const char* archive, const char* model, int32_t material, bool override,
         const Word* words, uint32_t n, const char* why) {
  w.visit(w.ctx, {archive, model, material, override, words, n, why});
}

void undecoded_row(Walk& w, const char* archive, const char* model, const char* why) {
  ++w.counts->rows, ++w.counts->undecoded_rows, w.counts->undecoded_variants += 2;
  row(w, archive, model, -1, false, nullptr, 0, why);
  row(w, archive, model, -1, true, nullptr, 0, why);
}

// The rows of one model: the u32 at +0x28 is the offset of the material chunk: u32 count at
// +0x8, the materials from +0xC (0x15C bytes each), then the combiner records (0x28 each).
void model_rows(Walk& w, const char* archive, const char* name, uint64_t at) {
  Model md = {&w.view, at};
  Why why = {};
  const uint8_t* p = md.bytes(0x28, 4, &why);
  const uint64_t mats = p != nullptr ? le32(p) : 0;
  p = p != nullptr ? md.bytes(mats + 0x8, 4, &why) : nullptr;
  if (p == nullptr) return undecoded_row(w, archive, name, why.text);
  const uint32_t count = le32(p);
  if (count > 0x1000 || mats + 0xC + kMatSize * count > md.size()) {
    say(why.text, sizeof why.text, "material count %u does not fit the model", count);
    return undecoded_row(w, archive, name, why.text);
  }
  if (count != 0) ++w.counts->models;  // a model counts by its material rows
  const uint64_t bytes = kMatSize * count;
  if (bytes > w.mats_cap) {
    uint8_t* b = static_cast<uint8_t*>(realloc(w.mats, bytes));
    if (b == nullptr) return void(w.oom = true);
    w.mats = b, w.mats_cap = bytes;
  }
  if (count != 0) {
    p = md.bytes(mats + 0xC, bytes, &why);
    if (p == nullptr) return undecoded_row(w, archive, name, why.text);
    memcpy(w.mats, p, bytes);
  }
  for (uint32_t i = 0; i < count; ++i) {
    ++w.counts->rows;
    bool any = false;
    for (int v = 0; v < 2; ++v) {
      Word words[kMaxWords];
      uint32_t n = 0;
      Why vwhy = {};
      if (material_words(md, mats, count, w.mats + kMatSize * i, v == 1, words, &n, &vwhy)) {
        row(w, archive, name, int32_t(i), v == 1, words, n, nullptr);
      } else {
        any = true;
        ++w.counts->undecoded_variants;
        row(w, archive, name, int32_t(i), v == 1, nullptr, 0, vwhy.text);
      }
    }
    if (any) ++w.counts->undecoded_rows;
  }
}

bool add_model(Walk& w, uint64_t at, const char* name) {
  if (w.nmodels == w.capmodels) {
    const uint32_t cap = w.capmodels ? 2 * w.capmodels : 64;
    Walk::Named* m = static_cast<Walk::Named*>(realloc(w.models, cap * sizeof *m));
    if (m == nullptr) return w.oom = true, false;
    w.models = m, w.capmodels = cap;
  }
  Walk::Named& m = w.models[w.nmodels++];
  m.at = at;
  snprintf(m.name, sizeof m.name, "%s", name);
  return true;
}

bool u32_at(View& v, uint64_t off, uint32_t* out) {
  const uint8_t* p = v.at(off, 4);
  if (p == nullptr) return false;
  *out = le32(p);
  return true;
}

// The ZAR archive layout is from the saved page https://problemkaputt.de/gbatek.htm ("3DS Files
// - Archive ZAR", listed in docs/reference/SOURCES.md): the header's u16 at +0x8 is the number
// of filetype entries, the u32 at +0xC, +0x10 and +0x14 the offsets of the filetype, file
// size/name and file offset sections; a filetype entry is 16 bytes, +0x0 its file count, +0x4
// the offset of its u32 file-index list and +0x8 the offset of its NUL-terminated type name
// (this parser reads only the type named "cmb"); the 8-byte file size/name entry i holds at
// +0x4 the offset of file i's NUL-terminated name, and the u32 file offset entry i is the
// offset of file i's data. ASSUMPTION: bytes above 0x7F in a name are latin-1 (the page names
// ASCII names); flips if a name has bytes that are not latin-1. False, with `why`, where the
// parse fails: the whole archive is one UNDECODED row.
bool zar_models(Walk& w, Why* why) {
  View& v = w.view;
  auto fail = [why](const char* what, uint64_t off) {
    say(why->text, sizeof why->text, "archive: %s at 0x%llx", what, (unsigned long long)off);
    return why->set = true, false;
  };
  const uint8_t* p = v.at(0x8, 2);
  if (p == nullptr) return fail("type count", 0x8);
  const uint32_t types = le16(p);
  uint32_t tt, ft, dt;
  if (!u32_at(v, 0xC, &tt) || !u32_at(v, 0x10, &ft) || !u32_at(v, 0x14, &dt))
    return fail("table offsets", 0xC);
  for (uint32_t t = 0; t < types; ++t) {
    uint32_t count, list, name;
    const uint64_t e = tt + 16ull * t;
    if (!u32_at(v, e, &count) || !u32_at(v, e + 4, &list) || !u32_at(v, e + 8, &name))
      return fail("type entry", e);
    p = v.at(name, 4);
    if (p == nullptr || memcmp(p, "cmb\0", 4) != 0) continue;
    for (uint32_t k = 0; k < count; ++k) {
      uint32_t i, off, no;
      if (!u32_at(v, list + 4ull * k, &i)) return fail("index list", list + 4ull * k);
      if (!u32_at(v, dt + 4ull * i, &off)) return fail("data offset", dt + 4ull * i);
      if (!u32_at(v, ft + 8ull * i + 4, &no)) return fail("file table", ft + 8ull * i + 4);
      // The name: bytes up to the first NUL from `no` (latin-1 encoded as UTF-8).
      char fname[256];
      size_t o = 0;
      bool ended = false;
      for (uint64_t b = no; b < v.size(); ++b) {
        p = v.at(b, 1);
        if (p == nullptr) break;
        if (*p == 0) {
          ended = true;
          break;
        }
        if (*p < 0x80 && o + 1 < sizeof fname) fname[o++] = char(*p);
        else if (*p >= 0x80 && o + 2 < sizeof fname)
          fname[o++] = char(0xC0 | *p >> 6), fname[o++] = char(0x80 | (*p & 0x3F));
      }
      if (!ended) return fail("file name without its end", no);
      fname[o] = 0;
      char model[300];
      snprintf(model, sizeof model, "%u:%s", k, fname);
      if (!add_model(w, off, model)) return false;
    }
  }
  return true;
}

// ASSUMPTION: a room .zsi has commands from the file's start + 0x10, 8 bytes each with the code
// in byte 0, ending at code 0x14; a mesh command (0x0A) names a header at base + u32(+0x4); the
// header has kind at +0x0 (0: entries of 8 bytes, two u32 model offsets each; 2: entries of 16
// bytes, s16 x, y, z, then two u32 offsets at +0x8 and +0xC; any other kind loads no model),
// entry count at +0x1, entries' offset at +0x4; an offset 0 is no model and each is relative to
// base (file start + 0x10). No saved page or site in this game confirms this; flips if a room's
// mesh offsets lead to no model the parser accepts.
bool zsi_models(Walk& w, Why* why) {
  View& v = w.view;
  auto fail = [why](const char* what, uint64_t off) {
    say(why->text, sizeof why->text, "archive: %s at 0x%llx", what, (unsigned long long)off);
    return why->set = true, false;
  };
  const uint64_t base = 0x10;
  for (uint64_t c = base; v.size() >= 7 && c < v.size() - 7; c += 8) {
    const uint8_t* p = v.at(c, 1);
    if (p == nullptr) return fail("command", c);
    const uint8_t code = p[0];
    if (code == 0x14) break;
    if (code != 0x0A) continue;
    uint32_t hoff;
    if (!u32_at(v, c + 4, &hoff)) return fail("command", c + 4);
    const uint64_t h = base + hoff;
    p = v.at(h, 2);
    if (p == nullptr) return fail("mesh header", h);
    const uint8_t kind = p[0], count = p[1];
    uint32_t eoff;
    if (!u32_at(v, h + 4, &eoff)) return fail("mesh header", h + 4);
    const uint64_t entries = base + eoff;
    if (kind != 0 && kind != 2) continue;
    const uint64_t size = kind == 0 ? 8 : 16, first = kind == 0 ? 0 : 8;
    for (uint32_t e = 0; e < count; ++e) {
      for (uint32_t s = 0; s < 2; ++s) {
        uint32_t off;
        const uint64_t at = entries + size * e + first + 4 * s;
        if (!u32_at(v, at, &off)) return fail("mesh entry", at);
        if (off == 0) continue;
        char model[32];
        snprintf(model, sizeof model, "mesh %u.%u", e, s);
        if (!add_model(w, base + off, model)) return false;
      }
    }
  }
  return true;
}

struct WalkFiles {
  Walk* w;
  const RomFs* fs;
};

bool walk_file(void* ctx, const char* path, uint64_t offset, uint64_t size) {
  WalkFiles& f = *static_cast<WalkFiles*>(ctx);
  Walk& w = *f.w;
  ++w.counts->files;
  const bool zar = ends_with(path, ".zar"), zsi = ends_with(path, ".zsi"),
             cmb = ends_with(path, ".cmb");
  if (!zar && !zsi && !cmb) return true;
  ++w.counts->archives;
  // The walk reads the file whole; one that runs past the image is read short.
  if (offset > f.fs->size) offset = f.fs->size;
  if (size > f.fs->size - offset) size = f.fs->size - offset;
  w.view.open(f.fs->fd, f.fs->base + offset, size);
  w.nmodels = 0;
  Why why = {};
  if (cmb) {
    add_model(w, 0, "-");
  } else if (!(zar ? zar_models(w, &why) : zsi_models(w, &why))) {
    if (w.oom) return false;
    undecoded_row(w, path, "-", why.text);
    return true;
  }
  for (uint32_t m = 0; m < w.nmodels && !w.oom; ++m) model_rows(w, path, w.models[m].name, w.models[m].at);
  return !w.oom;
}

// The output map the game's upload of `d`'s executable leaves in SH_OUTMAP_TOTAL (0x04F),
// SH_OUTMAP_O0-O6 (0x050-0x056) and VSH_OUTMAP_MASK (0x2BD), from its output table (SHBIN,
// "Output Table Entry": type, register, component mask; https://www.3dbrew.org/wiki/SHBIN,
// listed in docs/reference/SOURCES.md) and the semantics of GPU/Internal Registers
// (GPUREG_SH_OUTMAP_Oi: 0x1F for an unused component;
// https://www.3dbrew.org/wiki/GPU/Internal_Registers, listed in docs/reference/SOURCES.md).
// ASSUMPTION: each register named by an entry is one output, in register order (the mask's bits);
// an entry's i-th set component gets its type's i-th semantic (position 0x00-0x03, normquat
// 0x04-0x07, color 0x08-0x0B, texcoord0 0x0C-0x0D, texcoord0w 0x10, texcoord1 0x0E-0x0F, texcoord2
// 0x16-0x17, view 0x12-0x14), a component past its type's semantics and every other one 0x1F;
// flips if a draw of the game with this program reads another output map.
constexpr uint8_t kSemBase[9] = {0x00, 0x04, 0x08, 0x0C, 0x10, 0x0E, 0x16, 0xFF, 0x12};
constexpr uint8_t kSemCount[9] = {4, 4, 4, 2, 1, 2, 2, 0, 3};

}  // namespace

bool walk(const RomFs& fs, Visit visit, void* ctx, Counts* counts, char* err, size_t err_size) {
  *counts = {};
  Walk w;
  w.visit = visit, w.ctx = ctx, w.counts = counts;
  WalkFiles f = {&w, &fs};
  const bool ok = each_file(fs, walk_file, &f, err, err_size);
  if (w.oom) say(err, err_size, "no memory for a model's materials");
  free(w.mats);
  free(w.models);
  return ok && !w.oom;
}

bool vertex_from_shbin(const uint8_t* d, size_t n, Vertex* out, char* err, size_t err_size,
                       char** glsl) {
  *out = {};
  if (glsl != nullptr) *glsl = nullptr;
  auto in = [n](uint64_t off, uint64_t len) { return off <= n && len <= n - off; };
  // SHBIN layout (https://www.3dbrew.org/wiki/SHBIN, listed in docs/reference/SOURCES.md):
  // DVLB: magic, the number of DVLEs, their offsets (relative to the DVLB's start); the DVLP
  // follows the offset table.
  if (!in(0, 8) || memcmp(d, "DVLB", 4) != 0) return say(err, err_size, "not a DVLB"), false;
  const uint32_t ndvle = le32(d + 4);
  if (ndvle == 0 || !in(8, 4ull * ndvle)) return say(err, err_size, "no DVLE"), false;
  const uint64_t dvlp = 8 + 4ull * ndvle;
  if (!in(dvlp, 0x28) || memcmp(d + dvlp, "DVLP", 4) != 0)
    return say(err, err_size, "no DVLP after the header"), false;
  // DVLP +0x8/+0xC the blob's offset (from the DVLP) and size in words, +0x10/+0x14 the
  // operand descriptors' offset and count (8 bytes each).
  const uint64_t code = dvlp + le32(d + dvlp + 0x8), ncode = le32(d + dvlp + 0xC);
  const uint64_t ops = dvlp + le32(d + dvlp + 0x10), nops = le32(d + dvlp + 0x14);
  if (ncode > pica::kShaderCodeWords || nops > pica::kShaderOpdescs || !in(code, 4 * ncode) ||
      !in(ops, 8 * nops))
    return say(err, err_size, "the program or its descriptors do not fit"), false;
  // ASSUMPTION: the SHBIN's first executable is the vertex program the game draws with; flips if
  // a draw uses another executable.
  const uint64_t e = le32(d + 8);
  if (!in(e, 0x40) || memcmp(d + e, "DVLE", 4) != 0 || d[e + 6] != 0)
    return say(err, err_size, "the first DVLE is not a vertex shader"), false;
  const uint32_t main = le32(d + e + 0x8);
  const uint64_t outs = e + le32(d + e + 0x28), nouts = le32(d + e + 0x2C);
  if (!in(outs, 8 * nouts)) return say(err, err_size, "the output table does not fit"), false;
  uint32_t map[16], mask = 0;
  for (uint32_t r = 0; r < 16; ++r) map[r] = 0x1F1F1F1Fu;
  for (uint64_t i = 0; i < nouts; ++i) {
    const uint8_t* o = d + outs + 8 * i;
    const uint32_t type = le16(o), reg = le16(o + 2), comps = le16(o + 4);
    if (type > 8 || type == 7 || reg >= pica::kShaderOutputs || (comps & ~0xFu) != 0)
      return say(err, err_size, "output entry %u: type %u register %u mask %u", unsigned(i), type,
                 reg, comps),
             false;
    mask |= 1u << reg;
    uint32_t next = 0;
    for (uint32_t c = 0; c < 4; ++c) {
      if (!(comps >> c & 1)) continue;
      if (next < kSemCount[type]) {
        map[reg] = (map[reg] & ~(0xFFu << (8 * c))) | uint32_t(kSemBase[type] + next) << (8 * c);
      }
      ++next;
    }
  }
  // ASSUMPTION: the upload writes the blob from code word 0 (CODETRANSFER_INDEX 0) and each
  // operand descriptor as the first u32 of its 8-byte entry from descriptor 0, the entry point
  // the DVLE's main offset (VSH_ENTRYPOINT, 0x7FFF in bits 16-31 as vsh_config() requires); flips
  // if the GLSL of a draw of the game with this program differs.
  pica::Gpu g;
  auto w = [&g](uint32_t id, uint32_t value) {
    const uint32_t words[2] = {value, id | 0xFu << 16};
    g.submit(words, 2);
  };
  w(0x2CB, 0);
  for (uint64_t i = 0; i < ncode; ++i) w(0x2CC, le32(d + code + 4 * i));
  w(0x2D5, 0);
  for (uint64_t i = 0; i < nops; ++i) w(0x2D6, le32(d + ops + 8 * i));
  w(0x2BA, 0x7FFF0000u | (main & 0xFFFF));
  w(0x2B0, 0x7FFF0000u);
  uint32_t total = 0;
  for (uint32_t r = 0; r < pica::kShaderOutputs; ++r)
    if (mask >> r & 1) w(0x050 + total++, map[r]);
  w(0x04F, total);
  w(0x2BD, mask);
  if (g.status().stop != pica::Stop::kNone)
    return say(err, err_size, "the upload stops at 0x%03x", g.status().id), false;
  uint32_t stop = pica::vsh_config(g, &out->config);
  if (stop != pica::kNumRegs) return say(err, err_size, "vsh_config stops at 0x%03x", stop), false;
  char* source = nullptr;
  stop = pica::vsh_glsl(g, out->config, &source, &out->inputs);
  if (stop != pica::kNumRegs) return say(err, err_size, "vsh_glsl stops at 0x%x", stop), false;
  out->glsl_hash = fnv(source, strlen(source));
  if (glsl != nullptr) *glsl = source;
  else free(source);
  return true;
}

// --- the list -----------------------------------------------------------------------------------
List::~List() {
  free(vertex_glsl_);
  free(programs_);
  for (uint32_t i = 0; i < ntext_; ++i) free(texts_[i]);
  free(texts_);
  free(hashes_);
}

bool List::seen(uint64_t key) {
  if (key == 0) {
    const bool was = zero_hash_;
    zero_hash_ = true;
    return was;
  }
  if (2 * (nhashes_ + 1) > caphashes_) {
    const uint32_t cap = caphashes_ ? 2 * caphashes_ : 4096;
    uint64_t* t = static_cast<uint64_t*>(calloc(cap, sizeof *t));
    if (t == nullptr) return failed_ = true, true;
    for (uint32_t i = 0; i < caphashes_; ++i) {
      if (hashes_[i] == 0) continue;
      uint32_t j = uint32_t(hashes_[i]) & (cap - 1);
      while (t[j] != 0) j = (j + 1) & (cap - 1);
      t[j] = hashes_[i];
    }
    free(hashes_);
    hashes_ = t, caphashes_ = cap;
  }
  uint32_t j = uint32_t(key) & (caphashes_ - 1);
  for (; hashes_[j] != 0; j = (j + 1) & (caphashes_ - 1))
    if (hashes_[j] == key) return true;
  hashes_[j] = key;
  ++nhashes_;
  return false;
}

const char* List::intern(const char* text) {
  for (uint32_t i = 0; i < ntext_; ++i)
    if (strcmp(texts_[i], text) == 0) return texts_[i];
  if (ntext_ == captext_) {
    const uint32_t cap = captext_ ? 2 * captext_ : 16;
    char** t = static_cast<char**>(realloc(texts_, cap * sizeof *t));
    if (t == nullptr) return failed_ = true, nullptr;
    texts_ = t, captext_ = cap;
  }
  char* copy = strdup(text);
  if (copy == nullptr) return failed_ = true, nullptr;
  return texts_[ntext_++] = copy;
}

bool List::glsl(uint32_t i, char** source) const {
  *source = nullptr;
  if (i >= n_) return false;
  const Program& p = programs_[i];
  return pica::combiner_glsl(p.c, vertex_.config, p.textures, source, p.alpha_func, p.count,
                             p.w_buffer) == pica::kNumRegs;
}

// The program of these inputs, translated as fshader::Cache::get translates them; listed when
// its text is new. False when combiner_glsl() stops.
bool List::add_program(const pica::Combiner& c, const char* text, uint8_t alpha_func,
                       uint8_t count, bool w_buffer) {
  char* source = nullptr;
  if (pica::combiner_glsl(c, vertex_.config, text, &source, alpha_func, count, w_buffer) !=
      pica::kNumRegs)
    return false;
  const uint64_t hash = fnv(source, strlen(source));
  free(source);
  if (seen(hash) || failed_) return true;
  if (n_ == cap_) {
    const uint32_t cap = cap_ ? 2 * cap_ : 256;
    Program* p = static_cast<Program*>(realloc(programs_, cap * sizeof *p));
    if (p == nullptr) return failed_ = true, true;
    programs_ = p, cap_ = cap;
  }
  programs_[n_++] = {c, text, alpha_func, count, w_buffer, hash};
  if (count == pica::kCountFactorNonZero) ++counts_n_;
  return true;
}

// The lighting registers each variant starts from: the setup pica::lighting_check() lets through
// (one light, ambient only, nothing else enabled), so that a lit material's combiner is decoded
// with what the material itself selects (light_words()); the scene's lights are uniforms of the
// program, not its text. TEXUNIT_CONFIG (0x080) 0x7 turns units 0-2 on, so that a material's
// texture sources are read as a draw's (a unit that is off reads (0, 0, 0, 0),
// combiner_config()); texture 3 off.
// ASSUMPTION: these are the base register values of a draw of this game; flips if a draw meets a
// program the list misses or its GLSL differs.
constexpr uint32_t kLights[][2] = {{0x1C0, 0},          {0x1C2, 0},          {0x1D9, 0},
                                   {0x1C3, 0x80000400}, {0x1C4, 0xFF7FFFFF}, {0x142, 0},
                                   {0x149, 0},          {0x080, 0x7}};

// One decoded variant, in pipeline::Pipeline::draw's order: combiner_config(); the alpha test
// Never makes no program; the texture units the stages read (texunit_coords, texunit_glsl); the
// program with the fog off and on and in Z-buffer and W-buffer mode (fog is set by code per scene
// and the depth mode per draw; all are listed). When the colour channels depend on the lighting's
// output with lighting off and the draw gets past fragment_ops() and lighting_off_shown(), the draw
// counts its fragments; under zero_factor() with the kCountFactorNonZero program, listed too.
//
// A lit material's program also depends on whether a scene light that adds a term is positional
// (kLitPoint: its position and distance attenuation, on or off, are uniforms), so it is listed
// a second time with light 0 positional and coloured (kPointLight), where the vertex program
// maps what that program reads.
constexpr uint32_t kPointLight[][2] = {{0x140, 0x0FF3FCFF}, {0x142, 0x0FF3FCFF}, {0x149, 0},
                                       {0x1D4, 1}};
void List::add(const Word* words, uint32_t n) {
  ++variants_;
  add_variant(words, n, skips_);
}

bool List::add_variant(const Word* words, uint32_t n, uint32_t* skips) {
  pica::Gpu g;
  for (const auto& r : kLights) {
    const uint32_t w[2] = {r[1], r[0] | 0xFu << 16};
    g.submit(w, 2);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t w[2] = {words[i].value, uint32_t(words[i].reg) | 0xFu << 16};
    g.submit(w, 2);
  }
  if (g.status().stop != pica::Stop::kNone) return ++skips[kSkipWrite], false;
  pica::Combiner c;
  if (pica::combiner_config(g, &c) != pica::kNumRegs) return ++skips[kSkipCombiner], false;
  pica::Fragment f;
  if (pica::fragment_config(g, &f) != pica::kNumRegs) return ++skips[kSkipFragment], false;
  if (f.alpha_func == 0) return ++skips[kSkipNever], false;
  const uint32_t units = c.sources >> pica::kSrcTexture0 & 7;
  const char* text = nullptr;
  if (units != 0) {
    for (uint32_t u = 0; u < 3; ++u) {
      uint8_t uv[2];
      if ((units >> u & 1) && !pica::texunit_coords(vertex_.config, u, uv))
        return ++skips[kSkipTexcoords], false;
    }
    char buf[pica::kTexunitGlslMax];
    if (!pica::texunit_glsl(c, vertex_.config, units, buf, sizeof buf))
      return ++skips[kSkipTexcoords], false;
    text = intern(buf);
    if (text == nullptr) return false;
  }
  const bool counted = c.unknown_rgb && pica::fragment_ops(g) == pica::kNumRegs &&
                       pica::lighting_off_shown(c, f) == pica::kNumRegs &&
                       pica::zero_factor(c, nullptr, nullptr);
  auto add_all = [&](pica::Combiner& of) {
    for (int fog = 0; fog < 2; ++fog) {
      of.fog = fog != 0;
      for (int wb = 0; wb < 2; ++wb) {
        if (!add_program(of, text, f.alpha_func, pica::kCountNone, wb != 0)) return false;
        if (counted && !add_program(of, text, f.alpha_func, pica::kCountFactorNonZero, wb != 0))
          return false;
      }
    }
    return true;
  };
  if (!add_all(c)) return ++skips[kSkipGlsl], false;
  if (c.lit) {
    for (const auto& r : kPointLight) {
      const uint32_t w[2] = {r[1], r[0] | 0xFu << 16};
      g.submit(w, 2);
    }
    pica::Combiner point;
    if (pica::combiner_config(g, &point) == pica::kNumRegs &&
        pica::combiner_lit_mapped(point, vertex_.config) && !add_all(point))
      return ++skips[kSkipGlsl], false;
  }
  return true;
}

namespace {

struct Find {
  const char* path;
  uint64_t offset, size;
  bool found;
};

bool find_file(void* ctx, const char* path, uint64_t offset, uint64_t size) {
  Find& f = *static_cast<Find*>(ctx);
  if (f.found || strcmp(path, f.path) != 0) return true;
  f.offset = offset, f.size = size, f.found = true;
  return true;
}

void add_row(void* ctx, const Row& r) {
  if (r.why == nullptr) static_cast<List*>(ctx)->add(r.words, r.n);
}

}  // namespace

bool List::make(const RomFs& fs, const char* vertex_path, char* err, size_t err_size) {
  if (vertex_path == nullptr || *vertex_path == '\0')
    return say(err, err_size, "no vertex program path given"), false;
  Find f = {vertex_path, 0, 0, false};
  if (!each_file(fs, find_file, &f, err, err_size)) return false;
  if (!f.found) return say(err, err_size, "no %s in the RomFS", vertex_path), false;
  if (f.size == 0 || f.size > (1u << 20))
    return say(err, err_size, "%s: size %llu", vertex_path, (unsigned long long)f.size), false;
  uint8_t* d = static_cast<uint8_t*>(malloc(f.size));
  if (d == nullptr) return say(err, err_size, "no memory for %s", vertex_path), false;
  char why[160] = "";
  const bool read = read_at(fs, f.offset, d, f.size);
  free(vertex_glsl_);
  vertex_glsl_ = nullptr;
  const bool vertex =
      read && vertex_from_shbin(d, f.size, &vertex_, why, sizeof why, &vertex_glsl_);
  free(d);
  if (!vertex)
    return say(err, err_size, "%s: %s", vertex_path, read ? why : "cannot be read"), false;
  if (!walk(fs, add_row, this, &counts_, err, err_size)) return false;
  if (failed_) return say(err, err_size, "no memory for the list"), false;
  return true;
}

}  // namespace shaderlist
