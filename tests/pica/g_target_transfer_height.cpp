// A DisplayTransfer from a held colour buffer at another height (runtime/pica/replay/targets.cpp,
// Targets::transfer): a pair drawn and flushed as 240x400, then a 240x320 transfer from the same
// address runs in GL from the top input rows of the held buffer without reading it back; the
// output bytes equal the CPU path's at 1x and at 2/1 (native_screens and twice_screens). Only the
// input rows the transfer reads (its first out_h) have to be held: held 240x320, input 240x400,
// output 240x320 (crop) runs in GL too, also after the pair was 240x400 before; with all 400
// rows output it lacks rows and runs on the CPU.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[targets::kFcramBytes];
constexpr uint32_t kW = 240, kMaxH = 400;
constexpr uint32_t kColour = pica::kVramPhysical + 0x100000;
constexpr uint32_t kDepth = pica::kVramPhysical + 0x200000;
constexpr uint32_t kDst = targets::kFcramPhysical + 0x100000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A kW x h colour buffer and depth buffer; the draw writes colour only.
void setup(pica::Gpu& g, uint32_t h) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 0},
                              {0x115, 0}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint8_t* vram_at(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }
uint8_t* fcram_at(uint32_t pa) { return fcram + (pa - targets::kFcramPhysical); }

// A distinct pixel at every memory pixel of the 240x400 region: VRAM bytes A, B, G, R.
void initial() {
  memset(vram, 0, sizeof vram);
  for (uint32_t r = 0; r < kMaxH; ++r)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t c[4] = {0x80, uint8_t(r * 3 + 7), uint8_t(x ^ r), uint8_t(x + r)};
      memcpy(vram_at(kColour) + 4 * size_t(pica::tiled_index(x, r, kW)), c, 4);
    }
}

uint64_t reads() { return profile::count[profile::kReadColour]; }

// One run at 1x or 2/1: draw a band over the top memory rows of the held pair, FLUSH, then run
// the transfer from memory (`gl_path` false) or from the held colour buffer (`gl_path` true).
// The output bytes reach `out`.
void run(bool scaled, uint32_t held_h, uint32_t in_h, uint32_t out_h, bool gl_path, uint8_t* out,
         bool tall_first = false) {
  targets::native_screens = targets::twice_screens = scaled;
  initial();
  profile::reset();
  profile::on = true;
  pica::Gpu g;
  targets::Targets t(vram, fcram);
  g.set_renderer(&t);
  if (tall_first) {  // the pair held as 240x400 first, with a band in the rows past 320
    setup(g, kMaxH);
    CHECK(t.bind(g) == pica::kNumRegs);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, GLsizei(t.bound_gl_width()), 16);
    glClearColor(0x9A / 255.0f, 0xBC / 255.0f, 0xDE / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    put(g, 0x111, 1);
  }
  setup(g, held_h);
  CHECK(t.bind(g) == pica::kNumRegs);
  const uint32_t gh = t.bound_gl_height(), gw = t.bound_gl_width();
  CHECK(gw == (scaled ? 480u : 240u) && gh == (scaled ? 2u * held_h : held_h));
  const uint32_t band = scaled ? 16 : 8;
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, GLint(gh - band), GLsizei(gw), GLsizei(band));
  glClearColor(0x12 / 255.0f, 0x34 / 255.0f, 0x56 / 255.0f, 0x78 / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  // At a scale, GL rows that alternate inside each 2x2 memory pixel: the output written out must
  // take the same one of the two as the buffer's own reduction does.
  if (scaled && out_h < in_h && held_h < in_h) {
    glEnable(GL_SCISSOR_TEST);
    for (uint32_t y = 0; y < 8; ++y) {
      glScissor(0, GLint(gh - 40 + y), GLsizei(gw), 1);
      glClearColor(float(y) / 255.0f, float(y & 1), 0.5f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
    }
  }
  glDisable(GL_SCISSOR_TEST);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);

  const pica::Transfer tr = {kW, in_h, kW, out_h, out_h == in_h ? 0x1000u : 0x1004u};
  uint32_t in_bytes = 0, out_bytes = 0;
  CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
  uint8_t* dst = fcram_at(kDst);
  memset(dst, 0xA5, out_bytes);
  // The CPU path of a source the GL path would take: write it back first, so VRAM holds it.
  if (!gl_path && held_h >= out_h) CHECK(t.sync(kColour, kW * held_h * 4, false));
  const uint64_t before = reads();
  bool done = false;
  CHECK(t.transfer(tr, kColour, in_bytes, kDst, out_bytes, &done));
  CHECK(done == gl_path);
  if (gl_path) {
    CHECK(reads() == before);  // the held source is not read back
    CHECK(dst[0] == 0xA5 && dst[out_bytes - 1] == 0xA5);  // the output is held in GL
    CHECK(t.sync(kDst, out_bytes, false));
    CHECK(reads() == before + 1);  // only the output is written out
  } else {
    // The replay's CPU path: sync source and destination, then display_transfer on memory.
    CHECK(t.sync(kColour, in_bytes, false));
    CHECK(t.sync(kDst, out_bytes, true));
    pica::display_transfer(tr, vram_at(kColour), dst);
  }
  CHECK(t.finish());
  memcpy(out, dst, out_bytes);
  targets::native_screens = targets::twice_screens = false;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  static uint8_t cpu[240 * 320 * 3], gl[240 * 320 * 3], down[240 * 400 * 3];

  for (int scaled = 0; scaled < 2; ++scaled) {
    // Held 240x400, input 240x320: the held rows contain the input rows, so the transfer runs
    // in GL and its output equals the CPU path's.
    run(scaled == 1, 400, 320, 320, false, cpu);
    run(scaled == 1, 400, 320, 320, true, gl);
    CHECK(memcmp(cpu, gl, sizeof gl) == 0);
    // Held 240x320, input 240x400, output 240x320: the 80 rows the held surface lacks are not
    // read, so it runs in GL; also when the pair was held as 240x400 before.
    for (int tall = 0; tall < 2; ++tall) {
      run(scaled == 1, 320, 400, 320, false, cpu, tall == 1);
      run(scaled == 1, 320, 400, 320, true, gl, tall == 1);
      CHECK(memcmp(cpu, gl, sizeof gl) == 0);
    }
    // All 400 rows output from a held 240x320: it lacks rows, so it runs on the CPU.
    run(scaled == 1, 320, 400, 400, false, down);
  }
  glFinish();
  return pass("target_transfer_height");
}
