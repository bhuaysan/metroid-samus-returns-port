// A tiled to tiled RGBA8 2x2 downscale from held TextureCopy destinations in GL
// (runtime/pica/replay/targets.cpp, Targets::transfer): a held 240x400 colour buffer is copied
// with the game's TextureCopy shape (#248: input line 0x1E0 x 16 bytes, no gap; output line the
// same, gap 0x20 x 16 bytes) into a 256x512 tiled RGBA8 texture, then a 256x512 flags 0x02000020
// DisplayTransfer of that range runs in GL into a held Copy, then a second 128x256 downscale
// takes that held Copy in GL as the game's mipmap chain does. The output bytes equal the CPU
// path's (write the colour buffer out, copy, downscale), at 1x and at 2/1 (native_screens,
// twice_screens), the held copy is not written out, and the outputs are visible to copies_in().
// A copy whose tile-row stride does not match the transfer's input width runs on the CPU.
// Then a sequence of downscales over the same source (sequence()): unchanged memory, a write to
// uncovered tiles, a copy written out and made again, a write-back of the targets' own into
// uncovered tiles, and two sources and three sizes in turn. Each output equals the CPU path's,
// and only the tiles no copy covers and memory changed under are uploaded again
// (profile::gl_source_tiles). The passes take each held copy from its own texture: nothing is
// copied into a source (profile::kGlCopies), also with two copies in one input (two_copies()).
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 240, kH = 400;
constexpr uint32_t kTexW = 256, kTexH = 512, kOutW = 128, kOutH = 256;
constexpr uint32_t kOut2W = 64, kOut2H = 128;
constexpr uint32_t kColour = 0x18300000, kDepth = 0x18400000;
constexpr uint32_t kTex = 0x18500000, kOut = 0x18580000, kOut2 = 0x185A0000;
constexpr uint32_t kColourBytes = kW * kH * 4, kTexBytes = kTexW * kTexH * 4;
constexpr uint32_t kOutBytes = kOutW * kOutH * 4, kOut2Bytes = kOut2W * kOut2H * 4;
const pica::TextureCopy kCopy = {kColourBytes, 0x000001E0, 0x002001E0, 0xC};
const pica::Transfer kTransfer = {kTexW, kTexH, kTexW, kTexH, 0x02000020};
const pica::Transfer kTransfer2 = {kOutW, kOutH, kOutW, kOutH, 0x02000020};

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

// Colour memory pixel (x, r): A 0x80, B 0x50 | r >> 8, G r, R x (VRAM bytes A, B, G, R).
void fill_colour() {
  memset(vram, 0, sizeof vram);
  for (uint32_t r = 0; r < kH; ++r)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t c[4] = {0x80, uint8_t(0x50 | r >> 8), uint8_t(r), uint8_t(x)};
      memcpy(mem(kColour) + 4 * size_t(pica::tiled_index(x, r, kW)), c, 4);
    }
  for (uint32_t r = 0; r < kH; ++r)
    for (uint32_t x = 0; x < kW; ++x) mem(kDepth)[4 * size_t(pica::tiled_index(x, r, kW))] = 0;
}

// The destination textures' whole tiled spans before any copy writes them: distinct bytes in
// the source texture's gaps and in the rows and columns the game's copy does not write, and in
// the output textures until their reader syncs them.
void fill_tex() {
  for (uint32_t i = 0; i < kTexBytes; ++i) mem(kTex)[i] = uint8_t(i * 7 + 0x31);
  for (uint32_t i = 0; i < kOutBytes; ++i) mem(kOut)[i] = uint8_t(i * 5 + 0x47);
  for (uint32_t i = 0; i < kOut2Bytes; ++i) mem(kOut2)[i] = uint8_t(i * 3 + 0x59);
}

uint64_t reads() { return profile::count[profile::kReadColour]; }

// A drawn band over memory rows 0-15, x 0-23, then FLUSH, leaving the colour buffer held.
void draw_and_flush(pica::Gpu& g, targets::Targets& t) {
  CHECK(t.bind(g) == pica::kNumRegs);
  const uint32_t k = t.bound_gl_height() / kH;
  CHECK(k == (targets::twice_screens ? 2u : 1u) && t.bound_gl_width() == kW * k);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, GLint(kH - 16) * GLint(k), 24 * GLint(k), 16 * GLint(k));
  glClearColor(0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
}

// One run at 1x or 2/1. `gl_path` false runs the CPU path (write the held colour buffer out,
// TextureCopy on memory, DisplayTransfer on memory); true runs the TextureCopy in GL and both
// DisplayTransfers from held Copies in GL. The output bytes reach `out` and `out2`.
void run(bool scaled, bool gl_path, uint8_t* out, uint8_t* out2) {
  targets::native_screens = targets::twice_screens = scaled;
  fill_colour();
  fill_tex();
  profile::reset();
  profile::on = true;
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g);
  draw_and_flush(g, t);

  uint32_t copy_in = 0, copy_out = 0;
  CHECK(pica::texture_copy_sizes(kCopy, &copy_in, &copy_out));
  CHECK(copy_in == kColourBytes && copy_out == 49 * 8192 + 7680);
  uint32_t transfer_in = 0, transfer_out = 0;
  CHECK(pica::transfer_sizes(kTransfer, &transfer_in, &transfer_out));
  CHECK(transfer_in == kTexBytes && transfer_out == kOutBytes);
  uint32_t transfer2_in = 0, transfer2_out = 0;
  CHECK(pica::transfer_sizes(kTransfer2, &transfer2_in, &transfer2_out));
  CHECK(transfer2_in == kOutBytes && transfer2_out == kOut2Bytes);

  uint8_t sentinel[kTexBytes], out_sentinel[kOutBytes];
  memcpy(sentinel, mem(kTex), kTexBytes);
  memcpy(out_sentinel, mem(kOut), kOutBytes);

  if (gl_path) {
    bool done = false;
    CHECK(t.texture_copy(kCopy, kColour, copy_in, kTex, copy_out, &done) && done);
    const uint64_t before = reads();
    done = false;
    CHECK(t.transfer(kTransfer, kTex, transfer_in, kOut, transfer_out, &done) && done);
    CHECK(reads() == before);  // the held copy is not read back
    CHECK(profile::tally(profile::kGlCopies) == 1);  // the TextureCopy's pass alone
    CHECK(memcmp(mem(kTex), sentinel, kTexBytes) == 0);  // nor written out
    pica::TexUnit tu = {};
    tu.addr = kOut, tu.bytes = kOutBytes, tu.format = 0, tu.width = kOutW, tu.height = kOutH,
    tu.levels = 1;
    CHECK(t.sync(kOut, transfer_out, false, nullptr, &tu));
    CHECK(reads() == before);  // the output Copy is left for the texture cache
    targets::Targets::HeldCopy hc[targets::Targets::kCopies];
    CHECK(t.copies_in(tu, hc, targets::Targets::kCopies) == 1);
    CHECK(hc[0].texture != 0 && hc[0].x == 0 && hc[0].y == 0 && hc[0].width == kOutW &&
          hc[0].height == kOutH);
    done = false;
    CHECK(t.transfer(kTransfer2, kOut, transfer2_in, kOut2, transfer2_out, &done) && done);
    CHECK(reads() == before);  // the held output Copy feeds the next transfer in GL
    CHECK(memcmp(mem(kTex), sentinel, kTexBytes) == 0);
    CHECK(memcmp(mem(kOut), out_sentinel, kOutBytes) == 0);
    pica::TexUnit tu2 = {};
    tu2.addr = kOut2, tu2.bytes = kOut2Bytes, tu2.format = 0, tu2.width = kOut2W,
    tu2.height = kOut2H, tu2.levels = 1;
    CHECK(t.sync(kOut2, transfer2_out, false, nullptr, &tu2));
    CHECK(t.copies_in(tu2, hc, targets::Targets::kCopies) == 1);
    CHECK(hc[0].texture != 0 && hc[0].x == 0 && hc[0].y == 0 && hc[0].width == kOut2W &&
          hc[0].height == kOut2H);
    CHECK(t.sync(kOut2, transfer2_out, false));  // a reader of memory gets the outputs
    CHECK(t.sync(kOut, transfer_out, false));
    CHECK(reads() == before + 2);
    CHECK(memcmp(mem(kTex), sentinel, kTexBytes) == 0);  // the held copy is still not written out
  } else {
    CHECK(t.sync(kColour, copy_in, false));  // the held colour buffer written out
    CHECK(t.sync(kTex, copy_out, true));
    CHECK(t.sync(kOut, transfer_out, true));
    CHECK(t.sync(kOut2, transfer2_out, true));
    pica::texture_copy(kCopy, mem(kColour), mem(kTex));
    pica::display_transfer(kTransfer, mem(kTex), mem(kOut));
    pica::display_transfer(kTransfer2, mem(kOut), mem(kOut2));
  }
  memcpy(out, mem(kOut), kOutBytes);
  memcpy(out2, mem(kOut2), kOut2Bytes);
  CHECK(t.finish());
  targets::native_screens = targets::twice_screens = false;
}

// The sequence's own addresses and shapes: a second source and its chain's third level.
constexpr uint32_t kTexB = 0x18380000, kOut3 = 0x185B0000;
constexpr uint32_t kOut3W = 32, kOut3H = 64, kOut3Bytes = kOut3W * kOut3H * 4;
const pica::Transfer kTransfer3 = {kOut2W, kOut2H, kOut2W, kOut2H, 0x02000020};
// The tiles of the 256x512 source that the copy (240x400) does not cover.
constexpr uint64_t kUncovered = kTexW / 8 * (kTexH / 8) - kW / 8 * (kH / 8);
// Tiled RGBA8 to linear RGB8, 240x64: from the top rows of the held colour buffer, into rows of
// the source that no copy covers.
const pica::Transfer kLinear = {kW, 64, kW, 64, 0x00001000};
constexpr uint32_t kLinearAt = kTex + 0x64000;
constexpr uint32_t kLinearIn = kW * 64 * 4, kLinearOut = kW * 64 * 3;

struct Run {
  pica::Gpu g;
  targets::Targets t{vram};
  bool gl;
  uint8_t* out;  // the outputs of every step, one after the other
  size_t at = 0;
  explicit Run(bool gl_path, uint8_t* to) : gl(gl_path), out(to) {
    g.set_renderer(&t);
    setup(g);
  }
  // A new draw over the colour buffer (the band's colour `v`), flushed; on the CPU path also
  // written out to memory.
  void draw(int v) {
    CHECK(t.bind(g) == pica::kNumRegs);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, GLint(kH - 16), 24 + 8 * v, 16);
    glClearColor(float(v) / 16.0f, 0.5f, float(15 - v) / 16.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    if (!gl) CHECK(t.sync(kColour, kColourBytes, false));
  }
  // The game's TextureCopy of the colour buffer to `to`.
  void copy(uint32_t to) {
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::texture_copy_sizes(kCopy, &in_bytes, &out_bytes));
    if (gl) {
      bool done = false;
      CHECK(t.texture_copy(kCopy, kColour, in_bytes, to, out_bytes, &done) && done);
    } else {
      CHECK(t.sync(to, out_bytes, true));
      pica::texture_copy(kCopy, mem(kColour), mem(to));
    }
  }
  // One transfer, in GL or on the CPU; returns the tiles uploaded for it.
  uint64_t transfer(const pica::Transfer& tr, uint32_t src, uint32_t dst) {
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    const uint64_t before = profile::gl_source_tiles;
    if (gl) {
      bool done = false;
      CHECK(t.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
    } else {
      CHECK(t.sync(src, in_bytes, false));
      CHECK(t.sync(dst, out_bytes, true));
      pica::display_transfer(tr, mem(src), mem(dst));
    }
    return profile::gl_source_tiles - before;
  }
  // The bytes a reader of memory gets at `addr`, appended to `out`.
  void keep(uint32_t addr, uint32_t bytes) {
    CHECK(t.sync(addr, bytes, false));
    memcpy(out + at, mem(addr), bytes);
    at += bytes;
  }
  // The guest writes `bytes` of `value` at `addr`.
  void write(uint32_t addr, uint32_t bytes, int value) {
    CHECK(t.sync(addr, bytes, true));
    memset(mem(addr), value, bytes);
  }
};

constexpr size_t kSequenceBytes = 24 * size_t(kOutBytes);

size_t sequence(bool gl, uint8_t* out) {
  fill_colour();
  fill_tex();
  for (uint32_t i = 0; i < kTexBytes; ++i) mem(kTexB)[i] = uint8_t(i * 11 + 0x13);
  profile::reset();
  profile::on = true;
  Run r(gl, out);
  const auto uploads = [&](uint64_t n, uint64_t want) {
    if (gl && n != want) printf("uploaded %llu tiles, want %llu\n", (unsigned long long)n,
                                (unsigned long long)want);
    CHECK(!gl || n == want);
  };
  const auto downscale = [&](uint32_t src, uint64_t want) {
    uploads(r.transfer(kTransfer, src, kOut), want);
    r.keep(kOut, kOutBytes);
  };
  // The first: every uncovered tile.
  r.draw(1);
  r.copy(kTex);
  downscale(kTex, kUncovered);
  // Unchanged memory, a new copy: nothing.
  r.draw(2);
  r.copy(kTex);
  downscale(kTex, 0);
  // The guest writes two uncovered tiles, past the copy's span (which stays held).
  r.write(kTex + (55 * 32 + 7) * 256, 256, 0xA5);
  r.write(kTex + (63 * 32 + 31) * 256 + 16, 4, 0x3C);
  downscale(kTex, 2);
  downscale(kTex, 0);
  // A write to an uncovered tile inside the copy's span: the copy is written out first. The next
  // copy covers what that write-out changed, so only the written tile is uploaded.
  r.write(kTex + 31 * 256, 256, 0x66);
  r.draw(3);
  r.copy(kTex);
  downscale(kTex, 1);
  // The targets' own write into uncovered tiles: a transfer's output, held in GL, written by
  // finish(). 240 x 64 RGB8 is 180 tiles.
  r.draw(4);
  r.transfer(kLinear, kColour, kLinearAt);
  CHECK(r.t.finish());
  r.draw(5);
  r.copy(kTex);
  downscale(kTex, kLinearOut / 256);
  // A second source of the same size, then the smaller levels, then both sources again: each
  // source keeps what it uploaded.
  r.draw(6);
  r.copy(kTexB);
  // The whole chain before its outputs are read: each level takes the held one before it.
  uploads(r.transfer(kTransfer, kTexB, kOut), kUncovered);
  uploads(r.transfer(kTransfer2, kOut, kOut2), 0);
  uploads(r.transfer(kTransfer3, kOut2, kOut3), 0);
  r.keep(kOut, kOutBytes);
  r.keep(kOut2, kOut2Bytes);
  r.keep(kOut3, kOut3Bytes);
  r.draw(7);
  r.copy(kTex);
  downscale(kTex, 0);
  r.draw(8);
  r.copy(kTexB);
  downscale(kTexB, 0);
  CHECK(r.t.finish());
  CHECK(r.at <= kSequenceBytes);
  profile::on = false;
  return r.at;
}

// Two held copies of a 240x64 colour buffer, each in a part of one 256x512 input, the rest from
// memory. The bytes a reader of memory gets go to `out`.
void two_copies(bool gl, uint8_t* out) {
  constexpr uint32_t kRows = 64, kBytes = kW * kRows * 4;
  fill_colour();
  fill_tex();
  profile::reset();
  profile::on = true;
  Run r(gl, out);
  put(r.g, 0x11E, 1u << 24 | (kRows - 1) << 12 | kW);
  put(r.g, 0x06E, 1u << 24 | (kRows - 1) << 12 | kW);
  const pica::TextureCopy shape = {kBytes, 0x000001E0, 0x002001E0, 0xC};
  uint32_t in_bytes = 0, out_bytes = 0;
  CHECK(pica::texture_copy_sizes(shape, &in_bytes, &out_bytes));
  // Memory rows 0-63, x 0-239; and rows 256-319, x 16-255.
  const uint32_t at[2] = {kTex, kTex + 32 * 8192 + 2 * 256};
  for (int i = 0; i < 2; ++i) {
    CHECK(r.t.bind(r.g) == pica::kNumRegs);
    glClearColor(float(i + 1) / 4.0f, 0.5f, 0.25f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    put(r.g, 0x111, 1);
    if (!gl) {
      CHECK(r.t.sync(kColour, in_bytes, false));
      CHECK(r.t.sync(at[i], out_bytes, true));
      pica::texture_copy(shape, mem(kColour), mem(at[i]));
    } else {
      bool done = false;
      CHECK(r.t.texture_copy(shape, kColour, in_bytes, at[i], out_bytes, &done) && done);
    }
  }
  const uint64_t tiles = r.transfer(kTransfer, kTex, kOut);
  CHECK(!gl || tiles == kTexW * kTexH / 64 - 2 * (kBytes / 256));
  CHECK(!gl || profile::tally(profile::kGlCopies) == 2);
  r.keep(kOut, kOutBytes);
  CHECK(r.t.finish());
  profile::on = false;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  static uint8_t cpu[kOutBytes], gl[kOutBytes], cpu2[kOut2Bytes], gl2[kOut2Bytes];

  for (int scaled = 0; scaled < 2; ++scaled) {
    run(scaled == 1, false, cpu, cpu2);
    run(scaled == 1, true, gl, gl2);
    CHECK(memcmp(cpu, gl, sizeof gl) == 0);
    CHECK(memcmp(cpu2, gl2, sizeof gl2) == 0);
  }

  // A held copy whose tile-row stride differs from the transfer's input row stride does not
  // fit the GL path and runs on the CPU.
  {
    targets::native_screens = targets::twice_screens = false;
    fill_colour();
    fill_tex();
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g);
    draw_and_flush(g, t);
    uint32_t copy_in = 0, copy_out = 0;
    CHECK(pica::texture_copy_sizes(kCopy, &copy_in, &copy_out));
    bool done = false;
    CHECK(t.texture_copy(kCopy, kColour, copy_in, kTex, copy_out, &done) && done);
    const pica::Transfer narrow = {128, 32, 128, 32, 0x02000020};
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(narrow, &in_bytes, &out_bytes));
    done = true;
    CHECK(t.transfer(narrow, kTex, in_bytes, kOut, out_bytes, &done));
    CHECK(!done);
    CHECK(t.finish());
  }
  {
    static uint8_t a[kSequenceBytes], b[kSequenceBytes];
    targets::native_screens = targets::twice_screens = false;
    const size_t n = sequence(false, a), m = sequence(true, b);
    CHECK(n == m);
    CHECK(memcmp(a, b, n) == 0);
  }
  {
    static uint8_t a[kOutBytes], b[kOutBytes];
    two_copies(false, a);
    two_copies(true, b);
    CHECK(memcmp(a, b, sizeof a) == 0);
  }
  glFinish();
  return pass("target_downscale");
}
