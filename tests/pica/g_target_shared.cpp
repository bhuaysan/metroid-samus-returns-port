// Two colour and two depth buffers of one size drawn in turn as four pairs, (A, D1), (B, D1),
// (B, D2), (A, D2), each new pair naming one buffer of the pair before it again
// (runtime/pica/replay/targets.h): each buffer is held in GL once, so after the first four loads
// (one for each buffer) nothing is loaded from VRAM again and no held pair is dropped for an
// overlap. What each buffer holds reaches VRAM: a buffer used again that owes a flush's bytes has
// them set aside in GL when the draws move to it (#249; until then it was read back there), and
// its next flush gives them up, so nothing is read back while the pairs turn; the end writes
// each buffer's last flush. A 16x16 buffer is 1024 bytes; the counts and words below are worked
// out by hand.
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

// A 16x16 RGBA8 colour buffer and a D24S8 depth buffer, both written by draws.
void setup_at(pica::Gpu& g, uint32_t colour, uint32_t depth) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},        {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint32_t word(uint32_t pa, uint32_t i) {
  uint32_t v;
  memcpy(&v, vram + (pa - pica::kVramPhysical) + 4 * i, 4);
  return v;
}

// Every word of the buffer at `pa` is `want` (a clear writes the same word everywhere, so the
// tiling does not matter here).
bool all(uint32_t pa, uint32_t want) {
  for (uint32_t i = 0; i < kW * kH; ++i)
    if (word(pa, i) != want) return false;
  return true;
}

// Draw k: a clear of colour to R k + 1, G 0x10, B 0x20, A 0x30 (VRAM word R G B A from its most
// significant byte) and of depth to 1.0 with stencil k (VRAM word stencil k, depth 0xFFFFFF).
uint32_t colour_word(uint32_t k) { return (k + 1) << 24 | 0x102030u; }
uint32_t depth_word(uint32_t k) { return k << 24 | 0xFFFFFFu; }
void draw(uint32_t k) {
  glClearColor((k + 1) / 255.0f, 0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f);
  glClearDepthf(1.0f);
  glClearStencil(GLint(k));
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  profile::reset();
  profile::on = true;

  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  const uint32_t pairs[4][2] = {{kA, kD1}, {kB, kD1}, {kB, kD2}, {kA, kD2}};
  constexpr uint32_t kCycles = 10;
  uint32_t k = 0;
  for (uint32_t c = 0; c < kCycles; ++c)
    for (const auto& p : pairs) {
      setup_at(g, p[0], p[1]);
      CHECK(t.bind(g) == pica::kNumRegs);
      draw(k++);
      put(g, 0x111, 1);
      CHECK(g.status().stop == pica::Stop::kNone);
    }
  // Draw k - 4 went to (A, D1), k - 3 to (B, D1), k - 2 to (B, D2), k - 1 to (A, D2). Each bind
  // set aside the buffers it used again that owed a flush from another pair: in the first cycle
  // (B, D1) D1, (B, D2) B, (A, D2) A and D2; in each later one both buffers of each pair. Each
  // flush gave its buffers' copies up. Nothing was read back, VRAM holds what it held (zeros).
  CHECK(profile::gl_asides == 4 + (kCycles - 1) * 8);
  CHECK(profile::count[profile::kReadColour] == 0 && profile::count[profile::kDepthPass] == 0);
  CHECK(all(kA, 0) && all(kB, 0) && all(kD1, 0) && all(kD2, 0));
  CHECK(t.finish());
  CHECK(all(kA, colour_word(k - 1)) && all(kD2, depth_word(k - 1)));
  CHECK(all(kB, colour_word(k - 2)) && all(kD1, depth_word(k - 3)));

  // Four buffers loaded once each, colour and depth 2048 bytes each way; nothing else.
  const profile::LoadStat& first = profile::loads[profile::kLoadFirst];
  CHECK(first.count == 4 && first.colour_bytes == 2 * kBytes && first.depth_bytes == 2 * kBytes);
  uint64_t loads = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) loads += profile::loads[i].count;
  CHECK(loads == 4 && profile::count[profile::kLoad] == 4);
  for (int i = 0; i < profile::kOverlapKinds; ++i) CHECK(profile::overlaps[i] == 0);
  CHECK(profile::overlaps_frequent_n == 0);

  // A pair that shares bytes with a held buffer without being it (B's second half as a colour
  // buffer) still writes that buffer back and drops it: draw into B, flush, then bind B + 512.
  setup_at(g, kB, kD1);
  CHECK(t.bind(g) == pica::kNumRegs);
  draw(0x77);
  put(g, 0x111, 1);
  setup_at(g, kB + kBytes / 2, kD1);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(word(kB, 0) == colour_word(0x77));
  // Both held pairs with B lose it: (B, D1) names D1 again (depth-same), (B, D2) nothing.
  CHECK(profile::overlaps[profile::kOverlapDepthSame] == 1 &&
        profile::overlaps[profile::kOverlapPartial] == 1);
  CHECK(profile::loads[profile::kLoadOverlap].count == 1 &&
        profile::loads[profile::kLoadOverlap].colour_bytes == kBytes &&
        profile::loads[profile::kLoadOverlap].depth_bytes == 0);
  glFinish();
  return pass("target_shared");
}
