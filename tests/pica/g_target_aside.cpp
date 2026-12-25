// A buffer's flushed bytes set aside in GL at a pair switch (runtime/pica/replay/targets.cpp,
// Targets::set_aside): a buffer flushed in one pair and bound in another owes VRAM those bytes;
// they are copied in GL into a surface of their own, not read back. A reader before the
// buffer's next FLUSH gets them (colour and depth); that FLUSH gives them up unread; a set-aside
// copy whose slot is taken is written to VRAM first. 16x16 buffers; the words are worked out by
// hand.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 16, kH = 16, kBytes = kW * kH * 4;
constexpr uint32_t kA = 0x18100000, kB = 0x18110000, kD1 = 0x18120000, kD2 = 0x18130000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A 16x16 RGBA8 colour buffer and a D24S8 depth buffer; draws write colour when `colour_write`.
void setup_at(pica::Gpu& g, uint32_t colour, uint32_t depth, bool colour_write = true) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},        {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3}, {0x112, 0xF}, {0x113, colour_write ? 0xFu : 0u},
                              {0x114, 3},          {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint32_t word(uint32_t pa, uint32_t i) {
  uint32_t v;
  memcpy(&v, vram + (pa - pica::kVramPhysical) + 4 * i, 4);
  return v;
}
bool all(uint32_t pa, uint32_t want) {
  for (uint32_t i = 0; i < kW * kH; ++i)
    if (word(pa, i) != want) return false;
  return true;
}

// Draw k: colour R k + 1, G 0x10, B 0x20, A 0x30 (VRAM word R G B A from its most significant
// byte); depth 1.0 with stencil k (VRAM word stencil k, depth 0xFFFFFF).
uint32_t colour_word(uint32_t k) { return (k + 1) << 24 | 0x102030u; }
uint32_t depth_word(uint32_t k) { return k << 24 | 0xFFFFFFu; }
void draw(uint32_t k) {
  glClearColor((k + 1) / 255.0f, 0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f);
  glClearDepthf(1.0f);
  glClearStencil(GLint(k));
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

uint64_t reads() {
  return profile::count[profile::kReadColour] + profile::count[profile::kDepthPass];
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  profile::reset();
  profile::on = true;

  // A reader between the switch and the next FLUSH gets the first flush's bytes.
  {
    memset(vram, 0, sizeof vram);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, kA, kD1);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw(1);
    put(g, 0x111, 1);
    // (A, D2): A owes draw 1 from (A, D1); (B, D1): D1 does.
    setup_at(g, kA, kD2);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(profile::gl_asides == 1 && reads() == 0);
    draw(2);
    CHECK(t.sync(kA, kBytes, false));
    CHECK(all(kA, colour_word(1)));
    CHECK(profile::count[profile::kReadColour] == 1);
    put(g, 0x111, 1);
    setup_at(g, kB, kD1);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(profile::gl_asides == 2);
    draw(3);
    CHECK(t.sync(kD1, kBytes, false));
    CHECK(all(kD1, depth_word(1)));
    put(g, 0x111, 1);
    CHECK(t.finish());
    CHECK(all(kA, colour_word(2)) && all(kD2, depth_word(2)));
    CHECK(all(kB, colour_word(3)) && all(kD1, depth_word(3)));
  }

  // The next FLUSH first: given up, nothing read back, VRAM untouched until a reader.
  {
    memset(vram, 0, sizeof vram);
    profile::reset();
    profile::on = true;
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, kA, kD1);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw(1);
    put(g, 0x111, 1);
    setup_at(g, kA, kD2);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw(2);
    put(g, 0x111, 1);
    CHECK(profile::gl_asides == 1 && reads() == 0 && all(kA, 0));
    // The second flush's bytes, not the first's.
    CHECK(t.sync(kA, kBytes, false));
    CHECK(all(kA, colour_word(2)));
    CHECK(profile::count[profile::kReadColour] == 1);
    CHECK(t.finish());
    CHECK(all(kA, colour_word(2)) && all(kD1, depth_word(1)) && all(kD2, depth_word(2)));
  }

  // A set-aside copy whose slot is taken: written to VRAM first. (A, D2) does not write colour, so
  // its FLUSH leaves A's copy; four pairs of new buffers then take every slot.
  {
    memset(vram, 0, sizeof vram);
    profile::reset();
    profile::on = true;
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, kA, kD1);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw(1);
    put(g, 0x111, 1);
    setup_at(g, kA, kD2, false);
    CHECK(t.bind(g) == pica::kNumRegs);
    draw(2);  // the colour write is off in the pair: only depth is a change
    put(g, 0x111, 1);
    CHECK(profile::gl_asides == 1 && all(kA, 0));
    for (uint32_t p = 0; p < 4; ++p) {
      setup_at(g, 0x18200000 + p * 0x20000, 0x18210000 + p * 0x20000);
      CHECK(t.bind(g) == pica::kNumRegs);
      draw(10 + p);
      put(g, 0x111, 1);
    }
    CHECK(profile::loads[profile::kLoadEvict].count >= 1);
    CHECK(all(kA, colour_word(1)));
    CHECK(t.finish());
    CHECK(all(kA, colour_word(1)) && all(kD2, depth_word(2)));
  }
  glFinish();
  return pass("target_aside");
}
