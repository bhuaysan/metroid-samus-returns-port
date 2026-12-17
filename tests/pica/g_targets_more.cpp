// Checks that g_targets leaves open: what the render targets owe memory and where they must pay
// it. Each block pins one place of runtime/pica/replay/targets.cpp that a mutation could remove
// without any other test failing:
//   (1) finish() writes the transfer outputs still held in GL;
//   (2) a fifth pair of buffers evicts the oldest and writes back what its flush left, at once;
//   (3) a ninth transfer output takes the oldest slot and writes that output to memory first;
//   (4) transfer() syncs its destination as a writer: an owed output that part of it covers
//       reaches memory before the new output is made;
//   (5) screen_texture() of memory that an owed output only partly covers syncs it first.
// A sixth place, transfer()'s refusal of a source under an owed output, cannot be reached (see
// the end of this file).
// Every block uses only the order bind, draws, FLUSH and then readers or writers of memory, and
// never draws into a pair again after its FLUSH before the reader meets it, so it holds whether
// a FLUSH copies the changed buffers or only marks them as owed to memory.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[targets::kFcramBytes];

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A w x h RGBA8 colour buffer and a D24S8 depth buffer.
void setup_at(pica::Gpu& g, uint32_t w, uint32_t h, uint32_t colour, uint32_t depth) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},        {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint32_t word(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

// The first word of a 16 x 16 buffer in VRAM (memory pixel (0, 0): a full clear gives every pixel
// the same word, R in the top byte).
uint32_t first_word(uint32_t pa) { return word(vram + (pa - pica::kVramPhysical)); }

void paint(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  glClearColor(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
}

// A Targets with a pair of 128 x 16 buffers bound, its colour buffer filled with pseudo-random
// bytes in VRAM and then FLUSHed: the source of a DisplayTransfer in GL (the plain kind).
constexpr uint32_t kBig = 0x18010000, kBigDepth = 0x18014000;
const pica::Transfer kPlain = {128, 16, 128, 16, 0x1000};
constexpr uint32_t kFcram = 0x20100000;  // physical; step 0x2000 is clear of the 6144-byte output

struct Source {
  pica::Gpu gpu;
  targets::Targets u;
  uint32_t in_bytes = 0, out_bytes = 0;
  uint8_t ref[128 * 16 * 3];
  Source() : u(vram, fcram) {
    gpu.set_renderer(&u);
    setup_at(gpu, 128, 16, kBig, kBigDepth);
    CHECK(pica::transfer_sizes(kPlain, &in_bytes, &out_bytes));
    uint8_t* in = vram + (kBig - pica::kVramPhysical);
    uint32_t seed = 4242;
    for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
    pica::display_transfer(kPlain, in, ref);
    CHECK(u.bind(gpu) == pica::kNumRegs);
    put(gpu, 0x111, 1);
    CHECK(gpu.status().stop == pica::Stop::kNone);
  }
  uint8_t* out(uint32_t k) { return fcram + (kFcram + k * 0x2000 - targets::kFcramPhysical); }
  // The transfer into the heap at kFcram + k * 0x2000 + `extra`, in GL: must be done.
  void run(uint32_t k, uint32_t extra = 0) {
    bool done = false;
    CHECK(u.transfer(kPlain, kBig, in_bytes, kFcram + k * 0x2000 + extra, out_bytes, &done) && done);
  }
};

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // (1) finish() writes a transfer output that nothing read or wrote in memory.
  {
    Source s;
    memset(s.out(0), 0xA5, s.out_bytes);
    s.run(0);
    CHECK(s.out(0)[0] == 0xA5 && s.out(0)[s.out_bytes - 1] == 0xA5);  // held in GL
    CHECK(s.u.finish());
    CHECK(memcmp(s.out(0), s.ref, s.out_bytes) == 0);
  }

  // (2) Five pairs that share no byte: the fifth bind evicts the pair bound longest ago, and the
  // bytes its FLUSH left are in VRAM when the bind returns, not only at the end. The others are
  // still held, not written. Only colour is drawn (depth reads and writes off, as g_targets'
  // writer block).
  {
    pica::Gpu h;
    targets::Targets u(vram);
    h.set_renderer(&u);
    uint32_t colour[5], depth[5];
    for (uint32_t k = 0; k < 5; ++k) {
      colour[k] = 0x18100000 + k * 0x2000, depth[k] = colour[k] + 0x1000;
      memset(vram + (colour[k] - pica::kVramPhysical), 0, 16 * 16 * 4);
    }
    setup_at(h, 16, 16, colour[0], depth[0]);
    put(h, 0x114, 0);
    put(h, 0x115, 0);
    for (uint32_t k = 0; k < 4; ++k) {
      put(h, 0x11D, colour[k] >> 3);
      put(h, 0x11C, depth[k] >> 3);
      CHECK(u.bind(h) == pica::kNumRegs);
      paint(0x10 + k, 0x20, 0x30, 0x40);
      put(h, 0x111, 1);
    }
    CHECK(h.status().stop == pica::Stop::kNone);
    for (uint32_t k = 0; k < 4; ++k) CHECK(first_word(colour[k]) == 0);  // none paid yet
    put(h, 0x11D, colour[4] >> 3);
    put(h, 0x11C, depth[4] >> 3);
    CHECK(u.bind(h) == pica::kNumRegs);
    CHECK(first_word(colour[0]) == 0x10203040u);  // the evicted pair paid at the bind
    for (uint32_t k = 1; k < 5; ++k) CHECK(first_word(colour[k]) == 0);
    paint(0x14, 0x20, 0x30, 0x40);
    put(h, 0x111, 1);
    CHECK(u.finish());
    for (uint32_t k = 0; k < 5; ++k) CHECK(first_word(colour[k]) == (((0x10u + k) << 24) | 0x203040u));
    CHECK(h.status().stop == pica::Stop::kNone);
  }

  // (3) Nine outputs owed to nine destinations: the ninth takes the slot of the one made first,
  // and that one is in memory when the transfer returns; the other eight are still held in GL.
  {
    Source s;
    for (uint32_t k = 0; k < 9; ++k) memset(s.out(k), 0xA5, s.out_bytes);
    for (uint32_t k = 0; k < 8; ++k) s.run(k);
    for (uint32_t k = 0; k < 8; ++k) CHECK(s.out(k)[0] == 0xA5);
    s.run(8);
    CHECK(memcmp(s.out(0), s.ref, s.out_bytes) == 0);
    for (uint32_t k = 1; k < 9; ++k) CHECK(s.out(k)[0] == 0xA5 && s.out(k)[s.out_bytes - 1] == 0xA5);
    CHECK(s.u.finish());
    for (uint32_t k = 0; k < 9; ++k) CHECK(memcmp(s.out(k), s.ref, s.out_bytes) == 0);
  }

  // (4) A transfer whose destination covers part of an owed output makes that output memory's
  // first, so the new bytes win there. Output slot 1 holds A; slot 0 is free again (its output
  // was read), so the new output B takes slot 0 and finish() writes slot 0 before slot 1: without
  // the destination's sync, A's stale bytes would overwrite B's where they meet.
  {
    Source s;
    memset(s.out(0), 0xA5, 0x4000);
    memset(s.out(1), 0xA5, 0x4000);
    s.run(0);  // slot 0 owed
    s.run(1);  // A in slot 1, at out(1)
    CHECK(s.u.sync(kFcram, 1, false));  // reads slot 0's output: written, slot 0 free
    CHECK(memcmp(s.out(0), s.ref, s.out_bytes) == 0 && s.out(1)[0] == 0xA5);
    const uint32_t half = 3 * 128 * 8;  // 8 of the 16 rows
    s.run(1, half);                     // B: out(1) + half, covers A's second half
    // With the sync A is in memory now (all of it, B's range included); without it, still 0xA5.
    CHECK(memcmp(s.out(1), s.ref, half) == 0);
    CHECK(s.u.finish());
    // Memory: A's first half, then B whole from out(1) + half (B's bytes win over A's second half).
    CHECK(memcmp(s.out(1), s.ref, half) == 0);
    CHECK(memcmp(s.out(1) + half, s.ref, s.out_bytes) == 0);
  }

  // (5) screen_texture() of 8 rows where a 16-row output is owed: not the output's own texture,
  // so the screen is loaded from memory, after the output was written there. A screen is 240
  // pixels wide, so this block makes a 240 x 16 transfer of its own.
  {
    const pica::Transfer tr = {240, 16, 240, 16, 0x1000};
    const uint32_t src = 0x18020000, src_depth = 0x18024000, dst = 0x20200000;
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    pica::Gpu h;
    targets::Targets u(vram, fcram);
    h.set_renderer(&u);
    setup_at(h, 240, 16, src, src_depth);
    uint8_t* in = vram + (src - pica::kVramPhysical);
    for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t(i * 5 + (i >> 7) + 1);
    static uint8_t ref[240 * 16 * 3];
    pica::display_transfer(tr, in, ref);
    uint8_t* out = fcram + (dst - targets::kFcramPhysical);
    memset(out, 0xA5, out_bytes);
    CHECK(u.bind(h) == pica::kNumRegs);
    put(h, 0x111, 1);
    bool done = false;
    CHECK(u.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done && out[0] == 0xA5);
    const GLuint texture = u.screen_texture(dst, 8, 0);  // the output's first 8 rows
    CHECK(texture != 0 && u.gl_failure() == nullptr);
    CHECK(memcmp(out, ref, out_bytes) == 0);  // the output was written to memory first
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    static uint8_t texels[240 * 8 * 4];
    glReadPixels(0, 0, 240, 8, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    for (uint32_t n = 0; n < 240 * 8; ++n)
      CHECK(texels[4 * n] == ref[3 * n + 2] && texels[4 * n + 1] == ref[3 * n + 1] &&
            texels[4 * n + 2] == ref[3 * n] && texels[4 * n + 3] == 255);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    CHECK(glGetError() == GL_NO_ERROR);
  }

  // (6) transfer()'s refusal of a source that an owed output covers is not tested: it cannot be
  // reached, so the mutation that removes it is equivalent. The source must be exactly the colour
  // buffer of a held pair. An output made while that pair is held is refused earlier (its
  // destination meets a held buffer, another loop of transfer()); a pair bound while an output
  // is owed over its bytes reads them in bind() (sync), which writes the output to memory and
  // ends its debt.
  glFinish();
  return pass("targets_more");
}
