// A tiled to tiled RGBA8 2x2 downscale from held TextureCopy destinations in GL
// (runtime/pica/replay/targets.cpp, Targets::transfer): a held 240x400 colour buffer is copied
// with the game's TextureCopy shape (#248: input line 0x1E0 x 16 bytes, no gap; output line the
// same, gap 0x20 x 16 bytes) into a 256x512 tiled RGBA8 texture, then a 256x512 flags 0x02000020
// DisplayTransfer of that range runs in GL into a held Copy, then a second 128x256 downscale
// takes that held Copy in GL as the game's mipmap chain does. The output bytes equal the CPU
// path's (write the colour buffer out, copy, downscale), at 1x and at 2/1 (native_screens,
// twice_screens), the held copy is not written out, and the outputs are visible to copies_in().
// A copy whose tile-row stride does not match the transfer's input width runs on the CPU.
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
  glFinish();
  return pass("target_downscale");
}
