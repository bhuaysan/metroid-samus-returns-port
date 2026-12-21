// The render-target loads counted by cause (runtime/pica/replay/profile.h, targets.cpp): a pair
// loaded into a set that was never used (first use), into the set of a pair evicted because kSets
// pairs were held, dropped for sharing bytes with the new pair, dropped by a write in sync(), and
// dropped by FRAMEBUFFER_INVALIDATE. A 16x16 pair is 1024 bytes each of colour and depth, a
// 32x16 pair 2048 and a 16x8 pair 512; the counts and bytes below are worked out by hand.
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
const Expected kFirst{4, 4096, 4096};
const Expected kEvict{1, 2048, 2048};
const Expected kOverlap{1, 512, 512};
const Expected kWrite{1, 512, 512};
const Expected kInvalidate{1, 512, 512};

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
  // Four disjoint 16x16 pairs first use the four sets: 1024 bytes each way, 4096 in all.
  const uint32_t colour[5] = {0x18100000, 0x18102000, 0x18104000, 0x18106000, 0x18108000};
  const uint32_t depth[5] = {0x18101000, 0x18103000, 0x18105000, 0x18107000, 0x18109000};
  for (int k = 0; k < 4; ++k) {
    setup_at(g, 16, 16, colour[k], depth[k]);
    bind_and_flush(g, t);
  }
  // The fifth disjoint pair, 32x16 = 2048 bytes each way, evicts the pair bound longest ago.
  setup_at(g, 32, 16, colour[4], depth[4]);
  bind_and_flush(g, t);
  // A 16x8 pair (512 bytes each way) at the second pair's addresses shares bytes with it: the
  // held pair is dropped for the overlap and the new pair loads into its set.
  setup_at(g, 16, 8, colour[1], depth[1]);
  bind_and_flush(g, t);
  // A write over the current pair's bytes in sync() drops it; the same pair binds again, loading
  // 512 bytes each way into the set it left.
  CHECK(t.sync(colour[1] + 4, 4, true));
  CHECK(t.bind(g) == pica::kNumRegs);
  // INVALIDATE drops the changed pair; binding it again loads it into the set it left.
  put(g, 0x110, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
  CHECK(t.bind(g) == pica::kNumRegs);

  const Expected want[profile::kLoadCauses] = {kFirst, kEvict, kOverlap, kWrite, kInvalidate};
  uint64_t total = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) {
    const profile::LoadStat& s = profile::loads[i];
    CHECK(s.count == want[i].count);
    CHECK(s.colour_bytes == want[i].colour);
    CHECK(s.depth_bytes == want[i].depth);
    total += s.count;
  }
  CHECK(total == profile::count[profile::kLoad]);
  CHECK(total == 8);
  char line[512];
  profile::format_loads(line, sizeof line);
  CHECK(strcmp(line, "loads: first 4 (4096 colour, 4096 depth bytes), evict 1 (2048 colour, "
                     "2048 depth bytes), overlap 1 (512 colour, 512 depth bytes), write 1 (512 "
                     "colour, 512 depth bytes), invalidate 1 (512 colour, 512 depth bytes)") == 0);

  // Nothing is counted while the profile is off, and reset() clears the counts.
  put(g, 0x111, 1);  // flush the current pair so the next bind can move to another one
  CHECK(g.status().stop == pica::Stop::kNone);
  profile::on = false;
  setup_at(g, 8, 8, 0x18120000, 0x18121000);
  bind_and_flush(g, t);
  uint64_t after_off = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) after_off += profile::loads[i].count;
  CHECK(after_off == total);
  CHECK(profile::loads[profile::kLoadFirst].count == 4 &&
        profile::loads[profile::kLoadFirst].colour_bytes == 4096);
  profile::on = true;
  profile::reset();
  for (int i = 0; i < profile::kLoadCauses; ++i)
    CHECK(profile::loads[i].count == 0 && profile::loads[i].colour_bytes == 0 &&
          profile::loads[i].depth_bytes == 0);
  glFinish();
  return pass("target_loads");
}
