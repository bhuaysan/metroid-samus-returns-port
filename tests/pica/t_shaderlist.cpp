// The program list (runtime/pica/replay/shaderlist.h) on a synthetic RomFS written here byte
// by byte (no game data): a level-3 image (3dbrew RomFS), a SHBIN (3dbrew SHBIN), a ZAR
// archive, a room .zsi, a .cmb, a file the walk skips and a broken archive; the material
// layouts are the ASSUMPTIONs in shaderlist.cpp. The expected words follow from those fields.
#include <unistd.h>

#include <vector>

#include "combiner.h"
#include "shaderlist.h"
#include "vsh_test.h"

namespace {

using Bytes = std::vector<uint8_t>;

void p8(Bytes& b, size_t at, uint32_t v) {
  if (b.size() < at + 1) b.resize(at + 1);
  b[at] = uint8_t(v);
}
void p16(Bytes& b, size_t at, uint32_t v) { p8(b, at, v), p8(b, at + 1, v >> 8); }
void p32(Bytes& b, size_t at, uint32_t v) { p16(b, at, v), p16(b, at + 2, v >> 16); }
void pf(Bytes& b, size_t at, float f) {
  uint32_t v;
  memcpy(&v, &f, 4);
  p32(b, at, v);
}
void pad4(Bytes& b) { b.resize((b.size() + 3) & ~size_t(3)); }

// A combiner record (0x28 bytes, as shaderlist.cpp's stage_words() decodes it): combine modes,
// scales 1, buffer
// inputs, three RGB sources and operands, three alpha sources and operands, as GL-style enums.
struct Rec {
  uint16_t rgb, alpha, buf_rgb, buf_alpha, src[3], src_a[3];
};
void rec(Bytes& b, size_t at, const Rec& r) {
  p16(b, at, r.rgb), p16(b, at + 2, r.alpha), p16(b, at + 4, 1), p16(b, at + 6, 1);
  p16(b, at + 8, r.buf_rgb), p16(b, at + 0xA, r.buf_alpha);
  for (int j = 0; j < 3; ++j) {
    p16(b, at + 0xC + 2 * j, r.src[j]);
    p16(b, at + 0x12 + 2 * j, 0x300);    // source colour
    p16(b, at + 0x18 + 2 * j, r.src_a[j]);
    p16(b, at + 0x1E + 2 * j, 0x302);    // source alpha
  }
}

constexpr uint16_t kReplace = 0x1E01, kModulate = 0x2100, kPrimary = 0x8577, kFragPrimary = 0x6210,
                   kTex0 = 0x84C0, kPrevious = 0x8578, kNoBuf = 0x8579;

// A material (0x15C bytes): the lighting byte, stages and record indices, the alpha test, the
// blend byte and its record.
struct Mat {
  uint8_t lit;
  int32_t stages;
  int16_t idx[6];
  int8_t alpha_on;
  uint8_t ref;
  uint16_t func;
  uint8_t blend;
};
void mat(Bytes& b, size_t at, const Mat& m) {
  p8(b, at, m.lit);
  p32(b, at + 0x120, uint32_t(m.stages));
  for (int s = 0; s < 6; ++s) p16(b, at + 0x124 + 2 * s, uint16_t(m.idx[s]));
  p8(b, at + 0x130, uint8_t(m.alpha_on)), p8(b, at + 0x131, m.ref), p16(b, at + 0x132, m.func);
  p8(b, at + 0x138, m.blend);
  // Equation Add (0x8006) both halves, sources source alpha (0x302) and one (0x1), destinations
  // one minus source alpha (0x303) and zero (0x0); colour 0.5, 1, 0, -1.
  p16(b, at + 0x13C, 0x302), p16(b, at + 0x13E, 0x303), p16(b, at + 0x140, 0x8006);
  p16(b, at + 0x144, 0x1), p16(b, at + 0x146, 0x0), p16(b, at + 0x148, 0x8006);
  pf(b, at + 0x14C, 0.5f), pf(b, at + 0x150, 1.0f), pf(b, at + 0x154, 0.0f), pf(b, at + 0x158, -1.0f);
}

// A cmb model: +0x28 the chunk's offset (0x40); the chunk's count at +0x8, the materials from
// +0xC, the records after them.
Bytes model(const std::vector<Mat>& mats, const std::vector<Rec>& recs) {
  Bytes b(0x40, 0);
  memcpy(b.data(), "cmb ", 4);
  p32(b, 0x28, 0x40);
  p32(b, 0x40 + 0x8, uint32_t(mats.size()));
  for (size_t i = 0; i < mats.size(); ++i) mat(b, 0x40 + 0xC + 0x15C * i, mats[i]);
  const size_t r0 = 0x40 + 0xC + 0x15C * mats.size();
  for (size_t i = 0; i < recs.size(); ++i) rec(b, r0 + 0x28 * i, recs[i]);
  b.resize(r0 + 0x28 * recs.size());
  return b;
}

// M0: lighting off, one stage RGB Modulate(primary colour, texture 0), alpha Replace(texture 0);
// alpha test on, Greater (0x204), reference 0x80; blend on.
constexpr Mat kM0 = {0, 1, {0}, 1, 0x80, 0x204, 1};
// M1: lighting off, stage 0 RGB Modulate(source 1, texture 0) alpha Replace(texture 0), stage 1
// Replace(previous) with a buffer input that is not 0x8579; alpha test off (Always, 0x207), no
// blend: plain (source 1 with lighting off reads (0, 0, 0, 0) in combiner_config()).
constexpr Mat kM1 = {0, 2, {1, 2}, 0, 0, 0x207, 0};
// M2: its record's RGB combine mode is in no table: UNDECODED, both variants.
constexpr Mat kM2 = {0, 1, {3}, 0, 0, 0x207, 0};
// M3: no stage, blend byte 2: blend off in its own state, UNDECODED under the override.
constexpr Mat kM3 = {0, 0, {0}, 0, 0, 0x207, 2};
// M4: no stage, the alpha test on with Never (0x200): no program in its own state.
constexpr Mat kM4 = {0, 0, {0}, 1, 0, 0x200, 0};

const std::vector<Rec> kRecs = {
    {kModulate, kReplace, kNoBuf, kNoBuf, {kPrimary, kTex0, kPrimary}, {kTex0, kPrimary, kPrimary}},
    {kModulate, kReplace, kNoBuf, kNoBuf, {kFragPrimary, kTex0, kPrimary}, {kTex0, kPrimary, kPrimary}},
    {kReplace, kReplace, kPrevious, kNoBuf, {kPrevious, kPrimary, kPrimary}, {kPrevious, kPrimary, kPrimary}},
    {0x1234, kReplace, kNoBuf, kNoBuf, {kPrimary, kPrimary, kPrimary}, {kPrimary, kPrimary, kPrimary}},
};

// A ZAR archive with one type "cmb" holding `m`: types at +0x8, the type, file and data-offset
// tables' offsets at +0xC, +0x10, +0x14 (the layout in shaderlist.cpp's zar_models()).
Bytes zar(const Bytes& m) {
  Bytes b(0x80, 0);
  memcpy(b.data(), "ZAR\1", 4);
  p16(b, 0x8, 2);                     // two types: one not "cmb", then "cmb"
  p32(b, 0xC, 0x20), p32(b, 0x10, 0x40), p32(b, 0x14, 0x50);
  p32(b, 0x20, 1), p32(b, 0x24, 0x58), p32(b, 0x28, 0x60);   // type 0: "tex", file 0
  p32(b, 0x30, 1), p32(b, 0x34, 0x5C), p32(b, 0x38, 0x64);   // type 1: "cmb", file 1
  p32(b, 0x48 + 4, 0x68);             // file 1's name at 0x68
  p32(b, 0x50 + 4, 0x80);             // file 1's data at 0x80
  p32(b, 0x58, 0), p32(b, 0x5C, 1);   // the index lists
  memcpy(b.data() + 0x60, "tex", 4);
  memcpy(b.data() + 0x64, "cmb", 4);
  memcpy(b.data() + 0x68, "a.cmb", 6);
  b.insert(b.end(), m.begin(), m.end());
  return b;
}

// A room: commands from +0x10, a mesh command (0x0A) whose header (kind 2, one entry) names one
// model, then the end (0x14); offsets relative to +0x10.
Bytes zsi(const Bytes& m) {
  Bytes b(0x60, 0);
  p8(b, 0x10, 0x0A), p32(b, 0x14, 0x20);          // the header at base + 0x20 = 0x30
  p8(b, 0x18, 0x14);
  p8(b, 0x30, 2), p8(b, 0x31, 1), p32(b, 0x34, 0x30);  // entries at base + 0x30 = 0x40
  p32(b, 0x40 + 8, 0x50);                         // entry 0: model at base + 0x50 = 0x60
  b.insert(b.end(), m.begin(), m.end());
  return b;
}

// A SHBIN with one vertex executable: MOV o0-o2 from v0-v2, END; outputs position (o0, xyzw),
// colour (o1, xyzw), texcoord0 (o2, xy) and texcoord0w (o2, z). `lit`: also MOV o3, o4 from v3,
// v4, the quaternion (o3, xyzw) and the view vector (o4, xyz), which a lit material's lights read.
Bytes shbin(bool lit = false) {
  Bytes b(0x10, 0);
  memcpy(b.data(), "DVLB", 4);
  p32(b, 4, 1);
  const size_t dvlp = 0xC;
  const uint32_t n = lit ? 6 : 4;  // instructions; the descriptor and the DVLE follow them
  b.resize(dvlp + 0x28);
  memcpy(b.data() + dvlp, "DVLP", 4);
  const uint32_t code[] = {vt::f1(vt::kMov, vt::o(0), vt::v(0), 0, 0),
                           vt::f1(vt::kMov, vt::o(1), vt::v(1), 0, 0),
                           vt::f1(vt::kMov, vt::o(2), vt::v(2), 0, 0),
                           vt::f1(vt::kMov, vt::o(3), vt::v(3), 0, 0),
                           vt::f1(vt::kMov, vt::o(4), vt::v(4), 0, 0), vt::kEnd};
  const uint32_t at = 0x28 + 4 * n;
  p32(b, dvlp + 0x8, 0x28), p32(b, dvlp + 0xC, n);
  for (uint32_t i = 0; i < n; ++i) p32(b, dvlp + 0x28 + 4 * i, code[i + 1 == n ? 5 : i]);
  p32(b, dvlp + 0x10, at), p32(b, dvlp + 0x14, 1);
  p32(b, dvlp + at, vt::desc(vt::kAll)), p32(b, dvlp + at + 4, 0xF);
  const size_t e = dvlp + at + 8;
  p32(b, 8, uint32_t(e));
  b.resize(e + 0x40);
  memcpy(b.data() + e, "DVLE", 4);
  p8(b, e + 6, 0);
  p32(b, e + 0x8, 0), p32(b, e + 0xC, 3);
  p32(b, e + 0x28, 0x40), p32(b, e + 0x2C, n);
  const uint16_t outs[6][4] = {{0, 0, 0xF, 0}, {2, 1, 0xF, 0}, {3, 2, 0x3, 0},
                               {4, 2, 0x4, 0}, {1, 3, 0xF, 0}, {8, 4, 0x7, 0}};
  for (uint32_t i = 0; i < n; ++i)
    for (int k = 0; k < 4; ++k) p16(b, e + 0x40 + 8 * i + 2 * k, outs[i][k]);
  return b;
}

// The level-3 image: header, directory and file metadata, data. Root: the SHBIN, the ZAR, the
// .cmb, a text file; /scene/: the room and a ZAR whose type table lies past its end.
struct File {
  const char* name;
  Bytes data;
  uint32_t dir;  // 0 root, 1 /scene
};
Bytes name16(const char* s) {
  Bytes b;
  for (; *s; ++s) b.push_back(uint8_t(*s)), b.push_back(0);
  return b;
}
Bytes image(const std::vector<File>& files) {
  Bytes dm, fm, data;
  // Directories: root at 0 (no name), /scene at 0x18.
  const Bytes scene = name16("scene");
  dm.resize(0x18);
  p32(dm, 0x0, 0), p32(dm, 0x4, ~0u), p32(dm, 0x8, 0x18), p32(dm, 0xC, ~0u), p32(dm, 0x10, ~0u);
  p32(dm, 0x14, 0);
  p32(dm, 0x18, 0), p32(dm, 0x1C, ~0u), p32(dm, 0x20, ~0u), p32(dm, 0x24, ~0u), p32(dm, 0x28, ~0u);
  p32(dm, 0x2C, uint32_t(scene.size()));
  dm.insert(dm.end(), scene.begin(), scene.end());
  pad4(dm);
  uint32_t last[2] = {~0u, ~0u};
  for (const File& f : files) {
    const size_t at = fm.size();
    const Bytes n = name16(f.name);
    while (data.size() % 16) data.push_back(0);
    fm.resize(at + 0x20);
    p32(fm, at, f.dir ? 0x18 : 0), p32(fm, at + 0x4, ~0u);
    p32(fm, at + 0x8, uint32_t(data.size())), p32(fm, at + 0xC, 0);
    p32(fm, at + 0x10, uint32_t(f.data.size())), p32(fm, at + 0x14, 0);
    p32(fm, at + 0x18, ~0u), p32(fm, at + 0x1C, uint32_t(n.size()));
    fm.insert(fm.end(), n.begin(), n.end());
    pad4(fm);
    if (last[f.dir] == ~0u) p32(dm, f.dir ? 0x18 + 0xC : 0xC, uint32_t(at));
    else p32(fm, last[f.dir] + 0x4, uint32_t(at));
    last[f.dir] = uint32_t(at);
    data.insert(data.end(), f.data.begin(), f.data.end());
  }
  Bytes b(0x28, 0);
  const uint32_t dmo = 0x28, fmo = uint32_t(dmo + dm.size());
  uint32_t datao = uint32_t(fmo + fm.size());
  datao = (datao + 15) & ~15u;
  p32(b, 0, 0x28), p32(b, 0xC, dmo), p32(b, 0x10, uint32_t(dm.size()));
  p32(b, 0x1C, fmo), p32(b, 0x20, uint32_t(fm.size())), p32(b, 0x24, datao);
  b.insert(b.end(), dm.begin(), dm.end());
  b.insert(b.end(), fm.begin(), fm.end());
  b.resize(datao);
  b.insert(b.end(), data.begin(), data.end());
  return b;
}

struct Seen {
  int rows = 0;
  shaderlist::Word m0[shaderlist::kMaxWords], m1o[shaderlist::kMaxWords];
  uint32_t n0 = 0, n1o = 0;
  char why_m2[160] = "", why_m3o[160] = "", why_bad[160] = "";
  char first[64] = "", room[64] = "";
};

void visit(void* ctx, const shaderlist::Row& r) {
  Seen& s = *static_cast<Seen*>(ctx);
  ++s.rows;
  if (s.rows == 1) snprintf(s.first, sizeof s.first, "%s|%s|%d", r.archive, r.model, r.material);
  if (strcmp(r.archive, "/a.zar") == 0) {
    if (r.material == 0 && !r.override && r.why == nullptr)
      memcpy(s.m0, r.words, r.n * sizeof *r.words), s.n0 = r.n;
    if (r.material == 1 && r.override && r.why == nullptr)
      memcpy(s.m1o, r.words, r.n * sizeof *r.words), s.n1o = r.n;
    if (r.material == 2 && !r.override && r.why != nullptr) snprintf(s.why_m2, 160, "%s", r.why);
    if (r.material == 3 && r.override && r.why != nullptr) snprintf(s.why_m3o, 160, "%s", r.why);
  }
  if (strcmp(r.archive, "/scene/r.zsi") == 0 && !r.override)
    snprintf(s.room, sizeof s.room, "%s|%d", r.model, r.material);
  if (strcmp(r.archive, "/scene/bad.zar") == 0 && r.why != nullptr) snprintf(s.why_bad, 160, "%s", r.why);
}

// A level-3 image of raw tables (no names): `dm` and `fm` as given, no file data.
Bytes raw_image(const Bytes& dm, const Bytes& fm) {
  Bytes b(0x28, 0);
  const uint32_t dmo = 0x28, fmo = uint32_t(dmo + dm.size());
  p32(b, 0, 0x28), p32(b, 0xC, dmo), p32(b, 0x10, uint32_t(dm.size()));
  p32(b, 0x1C, fmo), p32(b, 0x20, uint32_t(fm.size())), p32(b, 0x24, uint32_t(fmo + fm.size()));
  b.insert(b.end(), dm.begin(), dm.end());
  b.insert(b.end(), fm.begin(), fm.end());
  return b;
}

shaderlist::RomFs put_image(int fd, const Bytes& img) {
  CHECK(ftruncate(fd, 0) == 0);
  CHECK(pwrite(fd, img.data(), img.size(), 0) == ssize_t(img.size()));
  return {fd, 0, img.size()};
}

void ignore_row(void*, const shaderlist::Row&) {}

struct FirstWhy {
  char why[160] = "";
};
void first_why(void* ctx, const shaderlist::Row& r) {
  FirstWhy& f = *static_cast<FirstWhy*>(ctx);
  if (f.why[0] == 0 && r.why != nullptr) snprintf(f.why, sizeof f.why, "%s", r.why);
}

// A player's RomFS passes romtool's check with its file contents only hashed, not parsed: the
// walk and the SHBIN decode must refuse a crafted table or header, never recurse, loop or write
// without bound.
void refusals(int fd) {
  char err[160] = "";
  shaderlist::Counts c;
  // The root directory names itself as its own child, its directory table 64 KiB long: refused
  // by the depth bound, not after a recursion as deep as the table allows (a stack overflow).
  {
    Bytes dm(0x10000, 0);
    p32(dm, 0x0, 0), p32(dm, 0x4, ~0u), p32(dm, 0x8, 0), p32(dm, 0xC, ~0u), p32(dm, 0x10, ~0u);
    p32(dm, 0x14, 0);
    err[0] = 0;
    CHECK(!shaderlist::walk(put_image(fd, raw_image(dm, Bytes(0x20, 0xFF))), ignore_row, nullptr,
                            &c, err, sizeof err));
    CHECK(err[0] != 0);
  }
  // The root's one file names itself as its next sibling: refused, not walked forever.
  {
    Bytes dm(0x18, 0), fm(0x24, 0);
    p32(dm, 0x0, 0), p32(dm, 0x4, ~0u), p32(dm, 0x8, ~0u), p32(dm, 0xC, 0), p32(dm, 0x10, ~0u);
    p32(dm, 0x14, 0);
    p32(fm, 0x0, 0), p32(fm, 0x4, 0), p32(fm, 0x18, ~0u), p32(fm, 0x1C, 2), p16(fm, 0x20, 'x');
    err[0] = 0;
    CHECK(!shaderlist::walk(put_image(fd, raw_image(dm, fm)), ignore_row, nullptr, &c, err,
                            sizeof err));
    CHECK(strstr(err, "outside its table") != nullptr);
  }
  // A SHBIN output entry naming register 16 (there are 16, o0-o15), or the types 7 and 9 (no
  // semantics, past the table): refused by name, nothing written past the output map.
  {
    const size_t outs = 0xC + 0x40 + 0x40;  // shbin(): the DVLE at 0x4C, its outputs at +0x40
    shaderlist::Vertex vx;
    Bytes sh = shbin();
    p16(sh, outs + 2, 16);
    err[0] = 0;
    CHECK(!shaderlist::vertex_from_shbin(sh.data(), sh.size(), &vx, err, sizeof err));
    CHECK(strstr(err, "output entry 0") != nullptr);
    for (uint16_t type : {uint16_t(7), uint16_t(9)}) {
      sh = shbin();
      p16(sh, outs + 8, type);
      err[0] = 0;
      CHECK(!shaderlist::vertex_from_shbin(sh.data(), sh.size(), &vx, err, sizeof err));
      CHECK(strstr(err, "output entry 1") != nullptr);
    }
  }
  // A stage's record index below 0 (s16): UNDECODED by that reason, not a record read from the
  // bytes before the records.
  {
    const Mat neg = {0, 1, {-1}, 0, 0, 0x207, 0};
    const std::vector<File> files = {{"n.cmb", model({neg}, kRecs), 0}};
    FirstWhy f;
    CHECK(shaderlist::walk(put_image(fd, image(files)), first_why, &f, &c, err, sizeof err));
    CHECK(c.undecoded_rows == 1 && c.undecoded_variants == 2);
    CHECK(strstr(f.why, "stage 0's record -1 is outside the model") != nullptr);
  }
}

// A room whose mesh header is of kind 0 (the layout in shaderlist.cpp's zsi_models(): entries
// of 8 bytes, two u32 model offsets each, no coordinates): entry 0 names no model, entry 1's
// first offset the model. Only this pins the kind 0 layout (a mutant reading kind 0 as 16-byte
// entries keeps the main fixture's words equal).
struct RoomRows {
  int rows = 0;
  char model[64] = "";
};
void room_row(void* ctx, const shaderlist::Row& r) {
  RoomRows& s = *static_cast<RoomRows*>(ctx);
  ++s.rows;
  if (s.model[0] == 0) snprintf(s.model, sizeof s.model, "%s|%d|%s", r.model, r.material,
                                r.why != nullptr ? r.why : "");
}
void room_kind0(int fd) {
  Bytes b(0x60, 0);
  p8(b, 0x10, 0x0A), p32(b, 0x14, 0x20);               // the header at base + 0x20 = 0x30
  p8(b, 0x18, 0x14);
  p8(b, 0x30, 0), p8(b, 0x31, 2), p32(b, 0x34, 0x30);  // kind 0, two entries at 0x40
  p32(b, 0x48, 0x50);                                  // entry 1, first: base + 0x50 = 0x60
  const Bytes m = model({kM0}, kRecs);
  b.insert(b.end(), m.begin(), m.end());
  const std::vector<File> files = {{"k.zsi", b, 0}};
  RoomRows s;
  shaderlist::Counts c;
  char err[160] = "";
  CHECK(shaderlist::walk(put_image(fd, image(files)), room_row, &s, &c, err, sizeof err));
  CHECK(c.models == 1 && c.rows == 1 && c.undecoded_rows == 0 && s.rows == 2);
  CHECK(strcmp(s.model, "mesh 1.0|0|") == 0);
}

uint32_t value(const shaderlist::Word* w, uint32_t n, uint32_t reg) {
  for (uint32_t i = 0; i < n; ++i)
    if (w[i].reg == reg) return w[i].value;
  return 0xDEADBEEF;
}

// A lit material's own lighting (light_words()): the plain one, a normal map in unit 1 with D0 by
// the view vector, one renormalized in unit 2 with clamped highlights; a bump mode and a D0 input
// that are not listed are UNDECODED; a material with the lighting off has none of these words.
struct Lit {
  uint32_t n = 0, undecoded = 0;
  uint32_t config0[8], config1[8], select[8], scale[8];
};
void lit_row(void* ctx, const shaderlist::Row& r) {
  Lit& l = *static_cast<Lit*>(ctx);
  if (r.override) return;
  if (r.why != nullptr) {
    l.undecoded += strstr(r.why, "lighting: ") != nullptr;
    return;
  }
  if (l.n == 8) return;
  l.config0[l.n] = value(r.words, r.n, 0x1C3), l.config1[l.n] = value(r.words, r.n, 0x1C4);
  l.select[l.n] = value(r.words, r.n, 0x1D1), l.scale[l.n++] = value(r.words, r.n, 0x1D2);
}
void lit_materials() {
  Mat m = kM1;
  m.lit = 1;
  Bytes b = model({m, m, m, m, m, kM1}, kRecs);
  // unit, bump mode, renormalize, clamp, D0, its input.
  const uint32_t f[6][6] = {{0x84C0, 0x62C8, 0, 0, 0, 0x62A0}, {0x84C1, 0x62C9, 0, 0, 1, 0x62A2},
                            {0x84C2, 0x62C9, 1, 1, 1, 0x62A0}, {0x84C0, 0x62CA, 0, 0, 0, 0x62A0},
                            {0x84C0, 0x62C8, 0, 0, 1, 0x62A1}, {0, 0, 0, 0, 0, 0}};
  for (uint32_t i = 0; i < 6; ++i) {
    const size_t at = 0x40 + 0xC + 0x15C * i;
    p16(b, at + 0xDC, f[i][0]), p16(b, at + 0xDE, f[i][1]), p8(b, at + 0xE0, f[i][2]);
    p8(b, at + 0xEA, f[i][3]), p8(b, at + 0xEB, f[i][4]), p16(b, at + 0xF2, f[i][5]);
    pf(b, at + 0xF4, 1.0f);
  }
  char path[] = "/tmp/t_shaderlist-XXXXXX";
  const int fd = mkstemp(path);
  CHECK(fd >= 0);
  unlink(path);
  Lit l;
  shaderlist::Counts c;
  char err[160] = "";
  CHECK(shaderlist::walk(put_image(fd, image({{"m.cmb", b, 0}})), lit_row, &l, &c, err, sizeof err));
  close(fd);
  CHECK(l.n == 4 && l.undecoded == 2);
  CHECK(l.config0[0] == 0x80000400 && l.config1[0] == 0xFF7FFFFF && l.select[0] == 0);
  CHECK(l.config0[1] == 0xD0400400 && l.config1[1] == 0xFF7EFFFF && l.select[1] == 2);
  CHECK(l.config0[2] == 0x98800400 && l.config1[2] == 0xFF7EFFFF && l.select[2] == 0);
  CHECK(l.scale[0] == 0 && l.scale[1] == 0 && l.scale[2] == 0);
  CHECK(l.config0[3] == 0xDEADBEEF && l.config1[3] == 0xDEADBEEF);
}

// A lit material that reads source 1 is listed twice over: with the scene's lights directional
// and with a positional one, whose program reads the view vector and the attenuation table.
// Without the quaternion and view outputs (shbin()) there is no such program.
void point_programs() {
  Mat m = kM1;
  m.lit = 1;
  Bytes b = model({m}, kRecs);
  p16(b, 0x40 + 0xC + 0xDC, 0x84C0), p16(b, 0x40 + 0xC + 0xDE, 0x62C8);
  for (const bool lit : {true, false}) {
    char path[] = "/tmp/t_shaderlist-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    unlink(path);
    const shaderlist::RomFs fs = put_image(fd, image({{"v.shbin", shbin(lit), 0}, {"m.cmb", b, 0}}));
    shaderlist::List list;
    char err[160] = "";
    CHECK(list.make(fs, "/v.shbin", err, sizeof err));
    uint32_t point = 0;
    for (uint32_t i = 0; i < list.size(); ++i) {
      char* src = nullptr;
      CHECK(list.glsl(i, &src));
      const bool p = (list[i].c.lit_shape & pica::kLitPoint) != 0;
      CHECK(p == (strstr(src, "pica_lut_da") != nullptr));
      point += p;
      free(src);
    }
    // Fog off and on, Z-buffer and W-buffer mode.
    if (point != (lit ? 4u : 0u)) printf("point programs %u of %u\n", point, list.size());
    CHECK(point == (lit ? 4u : 0u));
    close(fd);
  }
}

}  // namespace

int main() {
  lit_materials();
  point_programs();
  Bytes bad(0x40, 0);
  p16(bad, 0x8, 1), p32(bad, 0xC, 0x1000);  // a type table past the end
  const std::vector<File> files = {
      {"v.shbin", shbin(), 0},
      {"a.zar", zar(model({kM0, kM1, kM2, kM3}, kRecs)), 0},
      {"m.cmb", model({kM4}, kRecs), 0},
      {"x.txt", Bytes(16, 'x'), 0},
      {"r.zsi", zsi(model({kM0}, kRecs)), 1},
      {"bad.zar", bad, 1},
  };
  const Bytes img = image(files);
  char path[] = "/tmp/t_shaderlist-XXXXXX";
  const int fd = mkstemp(path);
  CHECK(fd >= 0);
  unlink(path);
  // Some bytes before the image: the RomFS is read at an offset, as from a ROM or an APK.
  const Bytes lead(0x123, 0xAA);
  CHECK(write(fd, lead.data(), lead.size()) == ssize_t(lead.size()));
  CHECK(write(fd, img.data(), img.size()) == ssize_t(img.size()));
  const shaderlist::RomFs fs = {fd, lead.size(), img.size()};

  // The walk: every file, the decoded ones' rows in order, the UNDECODED ones counted.
  Seen s;
  shaderlist::Counts c;
  char err[160] = "";
  CHECK(shaderlist::walk(fs, visit, &s, &c, err, sizeof err));
  CHECK(c.files == 6 && c.archives == 4 && c.models == 3 && c.rows == 7);
  CHECK(c.undecoded_rows == 3 && c.undecoded_variants == 5);
  CHECK(s.rows == 14);
  CHECK(strcmp(s.first, "/a.zar|0:a.cmb|0") == 0);  // the root's files first, the ZAR's model name
  CHECK(strcmp(s.room, "mesh 0.0|0") == 0);
  CHECK(strstr(s.why_m2, "enum 0x1234 not in the table of rgb combine") != nullptr);
  CHECK(strstr(s.why_m3o, "override with blend byte 2") != nullptr);
  CHECK(s.why_bad[0] != 0);

  // M0's words (material_words(), worked out by hand).
  CHECK(s.n0 == 2 + 4 + 5 * 5 + 6);
  CHECK(value(s.m0, s.n0, 0x08F) == 0 && value(s.m0, s.n0, 0x1C6) == 1);
  CHECK(value(s.m0, s.n0, 0x0C0) == 0x00030030);   // sources: primary 0, texture 0 is 3
  CHECK(value(s.m0, s.n0, 0x0C1) == 0);            // operands: source colour, source alpha
  CHECK(value(s.m0, s.n0, 0x0C2) == 0x00000001);   // RGB Modulate (1), alpha Replace (0)
  CHECK(value(s.m0, s.n0, 0x0C4) == 0);            // scales 1x
  CHECK(value(s.m0, s.n0, 0x0C8) == 0x0FFF0FFF && value(s.m0, s.n0, 0x0CB) == 0xFFFFFFFF);
  CHECK(value(s.m0, s.n0, 0x0F8) == 0x0FFF0FFF);   // stage 5, unused
  CHECK(value(s.m0, s.n0, 0x0E0) == 0);
  CHECK(value(s.m0, s.n0, 0x100) == 0x00E40100);
  CHECK(value(s.m0, s.n0, 0x101) == 0x01760000);   // Add, Add; src alpha 6, 1 - src alpha 7, one 1, zero 0
  CHECK(value(s.m0, s.n0, 0x103) == 0x0000FF7F);   // 0.5 -> 127, 1 -> 255, 0, -1 -> 0
  CHECK(value(s.m0, s.n0, 0x104) == 0x00008061);   // on, Greater (6), reference 0x80
  CHECK(value(s.m0, s.n0, 0x112) == 0xF);
  // M1 under the override: blend off becomes the literal's blend, the alpha test off; stage 1's
  // buffer input not 0x8579 sets bit 8.
  CHECK(value(s.m1o, s.n1o, 0x0E0) == 0x100);
  CHECK(value(s.m1o, s.n1o, 0x101) == 0x01760000 && value(s.m1o, s.n1o, 0x103) == 0xFFFFFFFF);
  CHECK(value(s.m1o, s.n1o, 0x104) == 0x10);       // enable 0, Always (1)
  CHECK(value(s.m1o, s.n1o, 0x112) == 0xF);
  CHECK(value(s.m1o, s.n1o, 0x0C0) == 0x00030031);  // stage 0 RGB reads source 1

  // The vertex program: the output map as the game's upload leaves it, and the GLSL of the same
  // program loaded the way tests/pica/vsh_test.h does, with that map written out by hand.
  shaderlist::Vertex vx;
  const Bytes sh = shbin();
  CHECK(shaderlist::vertex_from_shbin(sh.data(), sh.size(), &vx, err, sizeof err));
  CHECK(vx.config.outputs == 3 && vx.config.semantics == (0xFu | 0xF00u | 0x3000u | 0x10000u));
  CHECK(vx.config.colour[0] == 4 && vx.config.colour[3] == 7);
  CHECK(vx.config.texcoord[0][0] == 8 && vx.config.texcoord[0][1] == 9);
  {
    pica::Gpu g;
    const uint32_t code[] = {vt::f1(vt::kMov, vt::o(0), vt::v(0), 0, 0),
                             vt::f1(vt::kMov, vt::o(1), vt::v(1), 0, 0),
                             vt::f1(vt::kMov, vt::o(2), vt::v(2), 0, 0), vt::kEnd};
    const uint32_t d[] = {vt::desc(vt::kAll)};
    vt::load(g, code, 4, d, 1);
    const uint32_t map[3] = {0x03020100, 0x0B0A0908, 0x1F100D0C};
    vt::config(g, 0, 0, 3, map);
    pica::VshConfig v;
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    char* src = nullptr;
    uint32_t inputs = 0;
    CHECK(pica::vsh_glsl(g, v, &src, &inputs) == pica::kNumRegs);
    uint64_t h = 0xCBF29CE484222325u;
    for (const char* p = src; *p; ++p) h = (h ^ uint8_t(*p)) * 0x100000001B3u;
    free(src);
    CHECK(vx.glsl_hash == h && vx.inputs == 7);
  }

  // The list, in Z-buffer and W-buffer mode: M0 8 (fog off and on, W-buffer mode off and on, its
  // own alpha test and the override's), M1 4 (its override variant is the same text; source 1
  // with lighting off reads (0, 0, 0, 0), so no count programs), M3 4 (no stage; M4's override is
  // the same text, its own state an alpha test Never), the room's M0 the same as the ZAR's.
  shaderlist::List list;
  CHECK(list.make(fs, "/v.shbin", err, sizeof err));
  CHECK(list.vertex().glsl_hash == vx.glsl_hash);
  CHECK(list.counts().rows == 7 && list.variants() == 9);
  CHECK(list.skipped(shaderlist::kSkipNever) == 1);
  CHECK(list.size() == 16 && list.count_programs() == 0);
  uint32_t fog = 0, wbuffer = 0, counted = 0, textured = 0;
  for (uint32_t i = 0; i < list.size(); ++i) {
    fog += list[i].c.fog;
    wbuffer += list[i].w_buffer;
    counted += list[i].count == pica::kCountFactorNonZero;
    textured += list[i].textures != nullptr;
    // Each entry is what fshader::Cache::get translates: the same text, the same hash.
    char* src = nullptr;
    CHECK(pica::combiner_glsl(list[i].c, list.vertex().config, list[i].textures, &src,
                              list[i].alpha_func, list[i].count, list[i].w_buffer) ==
          pica::kNumRegs);
    uint64_t h = 0xCBF29CE484222325u;
    for (const char* p = src; *p; ++p) h = (h ^ uint8_t(*p)) * 0x100000001B3u;
    free(src);
    CHECK(h == list[i].glsl_hash);
    for (uint32_t j = 0; j < i; ++j) CHECK(list[j].glsl_hash != h);
  }
  CHECK(fog == 8 && wbuffer == 8 && counted == 0 && textured == 12);
  CHECK(list.texts() == 1);
  // The texts the links before play compile (shader_link.cpp's jobs): the vertex program's
  // and each entry's are the very texts their hashes are of, so that fshader::prelink saves each
  // under the key a draw's get() looks up; past the end there is none.
  {
    auto fnv = [](const char* p) {
      uint64_t h = 0xCBF29CE484222325u;
      for (; *p; ++p) h = (h ^ uint8_t(*p)) * 0x100000001B3u;
      return h;
    };
    CHECK(list.vertex_glsl() != nullptr && fnv(list.vertex_glsl()) == list.vertex().glsl_hash);
    for (uint32_t i = 0; i < list.size(); ++i) {
      char* src = nullptr;
      CHECK(list.glsl(i, &src) && src != nullptr && fnv(src) == list[i].glsl_hash);
      free(src);
    }
    char* past = reinterpret_cast<char*>(1);
    CHECK(!list.glsl(list.size(), &past) && past == nullptr);
  }
  // A RomFS without the SHBIN: refused by name.
  std::vector<File> none(files.begin() + 1, files.end());
  const Bytes img2 = image(none);
  CHECK(pwrite(fd, img2.data(), img2.size(), off_t(lead.size())) == ssize_t(img2.size()));
  shaderlist::List list2;
  CHECK(!list2.make({fd, lead.size(), img2.size()}, "/v.shbin", err, sizeof err));
  CHECK(strstr(err, "no /v.shbin") != nullptr);
  // A caller-supplied vertex path: none or empty is refused by name.
  {
    shaderlist::List l;
    CHECK(!l.make(fs, nullptr, err, sizeof err));
    CHECK(strstr(err, "no vertex program path") != nullptr);
    CHECK(!l.make(fs, "", err, sizeof err));
    CHECK(strstr(err, "no vertex program path") != nullptr);
  }
  // A walk that loops forever ends the test (SIGALRM) instead of hanging the gate.
  alarm(30);
  refusals(fd);
  alarm(0);
  room_kind0(fd);
  close(fd);
  return pass("shaderlist");
}
