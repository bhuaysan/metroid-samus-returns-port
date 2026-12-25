// The render-target loads counted by cause (runtime/pica/replay/profile.h, targets.cpp), one for
// each buffer loaded: into a surface that was never used (first use), into the surface of a
// buffer evicted because kSurfaces buffers were held, dropped for sharing bytes with the new
// pair, dropped by a write in sync() (with its pair), and dropped by FRAMEBUFFER_INVALIDATE. A
// w x h pair is w * h * 4 bytes each of colour and depth:
// 16x16 = 1024, 32x16 = 2048, 32x8 = 1024, 8x16 = 512 and 8x8 = 256; the counts and bytes below
// are worked out by hand.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A w x h RGBA8 colour buffer and a D24S8 depth buffer, both written by draws.
void setup_at(pica::Gpu& g, uint32_t w, uint32_t h, uint32_t colour, uint32_t depth) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},        {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

// Bind the pair the registers name, then FLUSH it so the next bind does not stop at the changed
// pair's registers.
void bind_and_flush(pica::Gpu& g, targets::Targets& t) {
  CHECK(t.bind(g) == pica::kNumRegs);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
}

struct Expected {
  uint64_t count, colour, depth;
};
const Expected kFirst{8, 3328, 3328};
const Expected kEvict{2, 2048, 2048};
const Expected kOverlap{2, 512, 512};
const Expected kWrite{2, 256, 256};
const Expected kInvalidate{2, 1024, 1024};
const Expected kAside{0, 0, 0};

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
  // Four disjoint pairs first use the eight surfaces: 16x16 (1024 bytes each way) twice, 32x8
  // (1024 bytes each way) once and 8x8 (256 bytes each way) once, 3328 bytes in all. The 32x8
  // pair and the 8x8 pair are kept for the invalidate and write cases below.
  const uint32_t colour[5] = {0x18100000, 0x18102000, 0x18104000, 0x18106000, 0x18108000};
  const uint32_t depth[5] = {0x18101000, 0x18103000, 0x18105000, 0x18107000, 0x18109000};
  setup_at(g, 16, 16, colour[0], depth[0]);
  bind_and_flush(g, t);
  setup_at(g, 16, 16, colour[1], depth[1]);
  bind_and_flush(g, t);
  setup_at(g, 32, 8, colour[2], depth[2]);
  bind_and_flush(g, t);
  setup_at(g, 8, 8, colour[3], depth[3]);
  bind_and_flush(g, t);
  // The fifth disjoint pair, 32x16 = 2048 bytes each way, evicts the two buffers bound longest
  // ago (the first 16x16 pair).
  setup_at(g, 32, 16, colour[4], depth[4]);
  bind_and_flush(g, t);
  // An 8x16 pair (512 bytes each way) at the second pair's addresses shares bytes with it, not
  // the same buffers (of another width, so no rows are taken from them in GL): the held buffers
  // are dropped for the overlap and the new ones load into their surfaces.
  setup_at(g, 8, 16, colour[1], depth[1]);
  bind_and_flush(g, t);
  // A write over the held 8x8 pair's colour bytes in sync() drops the pair; binding its
  // registers again loads 256 bytes each way into the surfaces it left.
  CHECK(t.sync(colour[3] + 4, 4, true));
  setup_at(g, 8, 8, colour[3], depth[3]);
  CHECK(t.bind(g) == pica::kNumRegs);
  // Flush the reloaded 8x8 pair so the bind can move to the held 32x8 pair. A reader of its
  // colour writes back the pair's flushed bytes and clears them from unwritten (no load), so the
  // bind that marks it changed does not meet the after-flush state; INVALIDATE then drops it, and
  // binding its registers again loads 1024 bytes each way into the surfaces it left.
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
  CHECK(t.sync(colour[2], 4, false));
  setup_at(g, 32, 8, colour[2], depth[2]);
  CHECK(t.bind(g) == pica::kNumRegs);
  put(g, 0x110, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
  CHECK(t.bind(g) == pica::kNumRegs);

  const Expected want[profile::kLoadCauses] = {kFirst, kEvict, kOverlap, kWrite, kInvalidate,
                                               kAside};
  uint64_t total = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) {
    const profile::LoadStat& s = profile::loads[i];
    CHECK(s.count == want[i].count);
    CHECK(s.colour_bytes == want[i].colour);
    CHECK(s.depth_bytes == want[i].depth);
    total += s.count;
  }
  CHECK(total == profile::count[profile::kLoad]);
  CHECK(total == 16);
  char line[512];
  profile::format_loads(line, sizeof line);
  CHECK(strcmp(line, "loads: first 8 (3328 colour, 3328 depth bytes), evict 2 (2048 colour, "
                     "2048 depth bytes), overlap 2 (512 colour, 512 depth bytes), write 2 (256 "
                     "colour, 256 depth bytes), invalidate 2 (1024 colour, 1024 depth bytes), "
                     "aside 0 (0 colour, 0 depth bytes); fills in GL 0, resized in GL 0, set aside "
                     "in GL 0") == 0);

  // Nothing is counted while the profile is off, and reset() clears the counts.
  put(g, 0x111, 1);  // flush the current pair so the next bind can move to another one
  CHECK(g.status().stop == pica::Stop::kNone);
  profile::on = false;
  setup_at(g, 8, 8, 0x18120000, 0x18121000);
  bind_and_flush(g, t);
  uint64_t after_off = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) after_off += profile::loads[i].count;
  CHECK(after_off == total);
  CHECK(profile::loads[profile::kLoadFirst].count == 8 &&
        profile::loads[profile::kLoadFirst].colour_bytes == 3328);
  profile::on = true;
  profile::reset();
  for (int i = 0; i < profile::kLoadCauses; ++i)
    CHECK(profile::loads[i].count == 0 && profile::loads[i].colour_bytes == 0 &&
          profile::loads[i].depth_bytes == 0);

  // Two shapes alternate at one address. Each gets its own pair of textures on first
  // use. Subsequent binds reuse the matching pair even with unused slots left.
  {
    pica::Gpu gpu;
    targets::Targets targets(vram);
    gpu.set_renderer(&targets);
    for (uint32_t width : {16u, 32u, 16u, 32u}) {
      setup_at(gpu, width, 8, colour[0], depth[0]);
      CHECK(targets.bind(gpu) == pica::kNumRegs);
      put(gpu, 0x110, 1);
      CHECK(gpu.status().stop == pica::Stop::kNone);
    }
    CHECK(profile::loads[profile::kLoadFirst].count == 4);
    CHECK(profile::loads[profile::kLoadInvalidate].count == 4);
  }
  glFinish();
  return pass("target_loads");
}
