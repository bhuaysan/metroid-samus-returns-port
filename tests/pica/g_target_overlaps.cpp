// The render-target overlap drops counted by kind (runtime/pica/replay/profile.h, targets.cpp):
// when a held pair shares bytes with the new pair it is written back, dropped and the new pair
// loaded. A pair with no writes set marks nothing changed, so bind() can move to another pair
// without a FLUSH; after each overlap drop a write in sync() drops the new pair so the next
// cycle starts with no pair held. A 16x16 pair is 1024 bytes each of colour and depth, 16x8 is
// 512; the counts and the frequent list below are worked out by hand:
//   resized      5: 16x16 -> 16x8 at the same colour and depth addresses
//   colour-same  4: same colour address, another depth address
//   depth-same   3: same depth address, another colour address
//   crossed      2: once the new depth range (512 bytes) lies inside the held colour range
//                    (1024), once the new colour range lies inside the held depth range
//   partial      1: colour ranges meet at different starts, with no cross overlap
// The cycles run lowest-count kinds first and interleave them, so first-seen order differs from
// frequency order: the most frequent pairs are resized 5, colour-same 4, depth-same 3 and, among
// the three count-1 pairs (partial and both crossed directions), the first seen, partial 1.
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

struct Pair {
  uint32_t w, h, colour, depth;
};

// Binds a w x h pair with every write flag clear: bind() marks it unchanged, so a later bind can
// switch to another pair without the changed-register stop.
void bind_pair(pica::Gpu& g, targets::Targets& t, const Pair& p) {
  const uint32_t dim = 1u << 24 | (p.h - 1) << 12 | p.w;
  const uint32_t regs[][2] = {{0x117, 0x2},          {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},          {0x06E, dim},          {0x11D, p.colour >> 3},
                              {0x11C, p.depth >> 3}, {0x112, 0},            {0x113, 0},
                              {0x114, 0},            {0x115, 0}};
  for (const auto& r : regs) put(g, r[0], r[1]);
  CHECK(t.bind(g) == pica::kNumRegs);
}

// Binds `held`, then `next`, which drops `held` for the overlap and records the relation. A
// write in sync() then drops `next`, leaving no pair held for the next cycle.
void overlap_cycle(pica::Gpu& g, targets::Targets& t, const Pair& held, const Pair& next) {
  bind_pair(g, t, held);
  bind_pair(g, t, next);
  CHECK(t.sync(next.colour, 4, true));
}

const Pair kResizedHeld{16, 16, 0x18010000, 0x18011000};
const Pair kResizedNew{16, 8, 0x18010000, 0x18011000};
const Pair kColourHeld{16, 16, 0x18020000, 0x18022000};
const Pair kColourNew{16, 16, 0x18020000, 0x18023000};
const Pair kDepthHeld{16, 16, 0x18030000, 0x18032000};
const Pair kDepthNew{16, 16, 0x18033000, 0x18032000};
const Pair kCrossedHeld{16, 16, 0x18040000, 0x18041000};
const Pair kCrossedNew{16, 8, 0x18042000, 0x18040200};
const Pair kCrossedReverseHeld{16, 16, 0x18044000, 0x18045000};
const Pair kCrossedReverseNew{16, 8, 0x18045200, 0x18046000};
const Pair kPartialHeld{16, 16, 0x18050000, 0x18051000};
const Pair kPartialNew{16, 16, 0x18050200, 0x18052000};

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
  for (int i = 0; i < 5; ++i) {
    if (i == 0) {
      overlap_cycle(g, t, kPartialHeld, kPartialNew);
      overlap_cycle(g, t, kCrossedHeld, kCrossedNew);
      overlap_cycle(g, t, kCrossedReverseHeld, kCrossedReverseNew);
    }
    if (i < 3) overlap_cycle(g, t, kDepthHeld, kDepthNew);
    if (i < 4) overlap_cycle(g, t, kColourHeld, kColourNew);
    overlap_cycle(g, t, kResizedHeld, kResizedNew);
  }

  const uint64_t want[profile::kOverlapKinds] = {5, 4, 3, 2, 1};
  uint64_t total = 0;
  for (int i = 0; i < profile::kOverlapKinds; ++i) {
    CHECK(profile::overlaps[i] == want[i]);
    total += profile::overlaps[i];
  }
  CHECK(total == 15);
  CHECK(total == profile::loads[profile::kLoadOverlap].count);

  CHECK(profile::overlaps_frequent_n == 4);
  const profile::OverlapPair kTop[4] = {
      {kResizedHeld.colour, kResizedHeld.depth, kResizedHeld.w, kResizedHeld.h,
       kResizedNew.colour, kResizedNew.depth, kResizedNew.w, kResizedNew.h},
      {kColourHeld.colour, kColourHeld.depth, kColourHeld.w, kColourHeld.h,
       kColourNew.colour, kColourNew.depth, kColourNew.w, kColourNew.h},
      {kDepthHeld.colour, kDepthHeld.depth, kDepthHeld.w, kDepthHeld.h,
       kDepthNew.colour, kDepthNew.depth, kDepthNew.w, kDepthNew.h},
      {kPartialHeld.colour, kPartialHeld.depth, kPartialHeld.w, kPartialHeld.h,
       kPartialNew.colour, kPartialNew.depth, kPartialNew.w, kPartialNew.h}};
  const uint64_t kTopCount[4] = {5, 4, 3, 1};
  for (int i = 0; i < 4; ++i) {
    const profile::OverlapPair& p = profile::overlaps_frequent[i].pair;
    CHECK(profile::overlaps_frequent[i].count == kTopCount[i]);
    CHECK(p.held_colour == kTop[i].held_colour && p.held_depth == kTop[i].held_depth &&
          p.held_width == kTop[i].held_width && p.held_height == kTop[i].held_height);
    CHECK(p.new_colour == kTop[i].new_colour && p.new_depth == kTop[i].new_depth &&
          p.new_width == kTop[i].new_width && p.new_height == kTop[i].new_height);
  }

  char line[1024];
  profile::format_overlaps(line, sizeof line);
  CHECK(strcmp(line,
               "overlaps: resized 5, colour-same 4, depth-same 3, crossed 2, partial 1; "
               "frequent: (held 0x18010000 0x18011000 16x16 -> new 0x18010000 0x18011000 16x8) "
               "5, (held 0x18020000 0x18022000 16x16 -> new 0x18020000 0x18023000 16x16) 4, "
               "(held 0x18030000 0x18032000 16x16 -> new 0x18033000 0x18032000 16x16) 3, "
               "(held 0x18050000 0x18051000 16x16 -> new 0x18050200 0x18052000 16x16) 1") == 0);

  // Nothing is counted while the profile is off, and reset() clears the counts and the list.
  profile::on = false;
  overlap_cycle(g, t, kPartialHeld, kPartialNew);
  CHECK(profile::overlaps[profile::kOverlapPartial] == 1);
  CHECK(profile::loads[profile::kLoadOverlap].count == total);
  CHECK(profile::overlaps_frequent_n == 4 && profile::overlaps_frequent[3].count == 1);
  profile::on = true;
  profile::reset();
  for (int i = 0; i < profile::kOverlapKinds; ++i) CHECK(profile::overlaps[i] == 0);
  CHECK(profile::overlaps_frequent_n == 0);
  profile::format_overlaps(line, sizeof line);
  CHECK(strcmp(line, "overlaps: resized 0, colour-same 0, depth-same 0, crossed 0, partial 0; "
                     "frequent: none") == 0);
  glFinish();
  return pass("target_overlaps");
}
