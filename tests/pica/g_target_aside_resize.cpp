// A set-aside depth copy bound at another height (runtime/pica/replay/targets.cpp, Targets::bind):
// a flushed 240x400 (or 240x320) pair has its depth buffer set aside in GL at a pair switch; the
// pair then binds the same addresses as 240x320 (or 240x400), both at 1x and at 2/1 with
// native_screens and twice_screens set. The shared memory rows come from the set-aside copy in
// GL (memory row r is GL row h - 1 - r), only the missing rows are loaded from VRAM, and the copy
// is not read back at the bind: it stays owed to VRAM until the next FLUSH writes it first. The
// final colour and depth bytes equal the path that materializes each pair to VRAM before the
// next bind. Counts and addresses are worked out by hand.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 240, kMaxH = 400, kBytes = kMaxH * kW * 4;
constexpr uint32_t kColour = pica::kVramPhysical + 0x100000;
constexpr uint32_t kDepth = pica::kVramPhysical + 0x200000;
constexpr uint32_t kOther = pica::kVramPhysical + 0x300000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A kW x h pair of RGBA8 colour and D24S8 depth at `colour`/`depth`, with the write enables.
void setup(pica::Gpu& g, uint32_t colour, uint32_t depth, uint32_t h, bool colour_write,
           bool depth_write) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},
                              {0x116, 0x3},
                              {0x11B, 0},
                              {0x11E, dim},
                              {0x06E, dim},
                              {0x11D, colour >> 3},
                              {0x11C, depth >> 3},
                              {0x112, colour_write ? 0xFu : 0u},
                              {0x113, colour_write ? 0xFu : 0u},
                              {0x114, depth_write ? 0x3u : 0u},
                              {0x115, depth_write ? 0x3u : 0u}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

// A distinct starting word at every memory pixel of the 240x400 region; depths are 0 and
// 0xFFFFFF only, so the depth/stencil read-back gives every word back.
void initial() {
  memset(vram, 0, sizeof vram);
  for (uint32_t r = 0; r < kMaxH; ++r)
    for (uint32_t x = 0; x < kW; ++x) {
      const size_t at = 4 * size_t(pica::tiled_index(x, r, kW));
      const uint32_t c = 0xC0000000u | (r << 16) | (x << 8) | ((r * 7 + x * 11) & 0xFF);
      const uint32_t d = ((r + x) & 0xFF) << 24 | (((r ^ x) & 1) ? 0xFFFFFFu : 0u);
      memcpy(vram + (kColour - pica::kVramPhysical) + at, &c, 4);
      memcpy(vram + (kDepth - pica::kVramPhysical) + at, &d, 4);
    }
}

// A full clear of the bound pair, and a full clear of the band GL rows 0-7 (memory rows h-8 to
// h-1).
void draw_full() {
  glDisable(GL_SCISSOR_TEST);
  glClearColor(0x11 / 255.0f, 0x22 / 255.0f, 0x33 / 255.0f, 0x44 / 255.0f);
  glClearDepthf(1.0f);
  glClearStencil(0x5A);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void draw_band(uint32_t h) {
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, GLsizei(kW), 8);
  glClearColor(0xAA / 255.0f, 0xBB / 255.0f, 0xCC / 255.0f, 0xDD / 255.0f);
  glClearDepthf(0.0f);
  glClearStencil(0x33);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  (void)h;
}

// The pair at `h` written to VRAM before the next pair binds (no buffer held across the bind).
void materialized(uint32_t h1, uint32_t h2, uint8_t* want_colour, uint8_t* want_depth) {
  initial();
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth, h1, true, true);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw_full();
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(t.finish());
  }
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth, h2, true, true);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw_band(h2);
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(t.finish());
  }
  memcpy(want_colour, vram + (kColour - pica::kVramPhysical), kBytes);
  memcpy(want_depth, vram + (kDepth - pica::kVramPhysical), kBytes);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  static uint8_t want_colour[kBytes], want_depth[kBytes];

  for (int scaled = 0; scaled < 2; ++scaled) {
    targets::native_screens = targets::twice_screens = scaled != 0;
    for (int way = 0; way < 2; ++way) {
      const uint32_t h1 = way == 0 ? 400 : 320, h2 = way == 0 ? 320 : 400;
      materialized(h1, h2, want_colour, want_depth);

      initial();
      profile::reset();
      profile::on = true;

      pica::Gpu g;
      targets::Targets t(vram);
      g.set_renderer(&t);
      setup(g, kColour, kDepth, h1, true, true);
      CHECK(t.bind(g) == pica::kNumRegs);
      draw_full();
      put(g, 0x111, 1);
      CHECK(g.status().stop == pica::Stop::kNone);

      // Another pair at the same height reuses the depth buffer, so bind() sets its flushed
      // bytes aside; INVALIDATE then drops the pair's held buffers, leaving only the set-aside
      // copy.
      setup(g, kOther, kDepth, h1, false, true);
      CHECK(t.bind(g) == pica::kNumRegs);
      CHECK(profile::gl_asides == 1);
      put(g, 0x110, 1);
      CHECK(g.status().stop == pica::Stop::kNone);

      const uint64_t depth_reads = profile::count[profile::kDepthPass];
      const uint64_t resizes = profile::gl_resizes;
      const uint64_t aside_loads = profile::loads[profile::kLoadAside].count;
      const uint64_t aside_bytes = profile::loads[profile::kLoadAside].depth_bytes;
      setup(g, kColour, kDepth, h2, true, true);
      CHECK(t.bind(g) == pica::kNumRegs);
      // The set-aside depth copy is not read back at the bind; the depth buffer takes its rows
      // from it in GL (colour and depth each resize), and when it grows it loads only the
      // missing rows from VRAM under the aside cause.
      CHECK(profile::count[profile::kDepthPass] == depth_reads);
      CHECK(profile::gl_resizes == resizes + 2);
      if (h2 > h1) {
        CHECK(profile::loads[profile::kLoadAside].count == aside_loads + 1);
        CHECK(profile::loads[profile::kLoadAside].depth_bytes ==
              aside_bytes + uint64_t(kW) * (h2 - h1) * 4);
      } else {
        CHECK(profile::loads[profile::kLoadAside].count == aside_loads);
        CHECK(profile::loads[profile::kLoadAside].depth_bytes == aside_bytes);
      }
      draw_band(h2);
      put(g, 0x111, 1);
      CHECK(g.status().stop == pica::Stop::kNone);
      CHECK(t.finish());
      CHECK(memcmp(vram + (kColour - pica::kVramPhysical), want_colour, kBytes) == 0);
      CHECK(memcmp(vram + (kDepth - pica::kVramPhysical), want_depth, kBytes) == 0);
    }
  }
  targets::native_screens = targets::twice_screens = false;
  glFinish();
  return pass("target_aside_resize");
}
