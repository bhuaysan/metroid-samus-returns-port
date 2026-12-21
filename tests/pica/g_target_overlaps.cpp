// The render-target overlap drops counted by kind (runtime/pica/replay/profile.h, targets.cpp):
// when a held buffer shares bytes with the new pair without being the same buffer, it is written
// back and dropped, and the held pair with it is counted by its relation to the new pair; a held
// buffer the new pair names again (same kind, address and size) stays held and drops nothing. A
// pair with no writes set marks nothing changed, so bind() can move to another pair without a
// FLUSH; after each cycle a write in sync() over the new pair's colour drops every held pair with
// it. A 16x16 pair is 1024 bytes each of colour and
// depth, 16x8 is 512; the counts, the frequent list and the loads below are worked out by hand:
//   resized      5: 16x16 -> 16x8 at the same colour and depth addresses
//   colour-same  0: same colour address, another depth address (4 cycles, the colour kept)
//   depth-same   0: same depth address, another colour address (3 cycles, the depth kept)
//   crossed      2: once the new depth range (512 bytes) lies inside the held colour range
//                    (1024), once the new colour range lies inside the held depth range
//   partial      1: colour ranges meet at different starts, with no cross overlap
// The cycles run lowest-count kinds first and interleave them, so first-seen order differs from
// frequency order: the most frequent pairs are resized 5 and, among the three count-1 pairs
// (partial and both crossed directions), all three in first-seen order, partial first.
// Loads, one for each buffer not held: each cycle loads the held pair's buffers and the new
// pair's buffers but a kept one, and but the resized pair's, whose 8 rows are taken from the
// held 16x16 in GL. The write drops the pairs it meets: in depth-same it meets only the new
// colour, so the new pair and the kept depth go, and the held colour stays held for the next
// depth-same cycle, which does not load it. Colour: resized 5 x 1024, colour-same 4 x 1024,
// depth-same 2048 + 2 x 1024, crossed 2 x 1536, partial 2048 = 18432 bytes; depth: resized
// 5 x 1024, colour-same 4 x 2048, depth-same 3 x 1024, crossed 2 x 1536, partial 2048 = 21504
// bytes; 41 buffers, and 10 taken in GL.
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

  const uint64_t want[profile::kOverlapKinds] = {5, 0, 0, 2, 1};
  uint64_t total = 0;
  for (int i = 0; i < profile::kOverlapKinds; ++i) {
    CHECK(profile::overlaps[i] == want[i]);
    total += profile::overlaps[i];
  }
  CHECK(total == 8);
  uint64_t loads = 0, colour = 0, depth = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) {
    loads += profile::loads[i].count;
    colour += profile::loads[i].colour_bytes;
    depth += profile::loads[i].depth_bytes;
  }
  CHECK(loads == 41 && colour == 18432 && depth == 21504 && profile::gl_resizes == 10);

  CHECK(profile::overlaps_frequent_n == 4);
  const profile::OverlapPair kTop[4] = {
      {kResizedHeld.colour, kResizedHeld.depth, kResizedHeld.w, kResizedHeld.h,
       kResizedNew.colour, kResizedNew.depth, kResizedNew.w, kResizedNew.h},
      {kPartialHeld.colour, kPartialHeld.depth, kPartialHeld.w, kPartialHeld.h,
       kPartialNew.colour, kPartialNew.depth, kPartialNew.w, kPartialNew.h},
      {kCrossedHeld.colour, kCrossedHeld.depth, kCrossedHeld.w, kCrossedHeld.h,
       kCrossedNew.colour, kCrossedNew.depth, kCrossedNew.w, kCrossedNew.h},
      {kCrossedReverseHeld.colour, kCrossedReverseHeld.depth, kCrossedReverseHeld.w,
       kCrossedReverseHeld.h, kCrossedReverseNew.colour, kCrossedReverseNew.depth,
       kCrossedReverseNew.w, kCrossedReverseNew.h}};
  const uint64_t kTopCount[4] = {5, 1, 1, 1};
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
               "overlaps: resized 5, colour-same 0, depth-same 0, crossed 2, partial 1; "
               "frequent: (held 0x18010000 0x18011000 16x16 -> new 0x18010000 0x18011000 16x8) "
               "5, (held 0x18050000 0x18051000 16x16 -> new 0x18050200 0x18052000 16x16) 1, "
               "(held 0x18040000 0x18041000 16x16 -> new 0x18042000 0x18040200 16x8) 1, "
               "(held 0x18044000 0x18045000 16x16 -> new 0x18045200 0x18046000 16x8) 1") == 0);

  // Nothing is counted while the profile is off, and reset() clears the counts and the list.
  profile::on = false;
  overlap_cycle(g, t, kPartialHeld, kPartialNew);
  CHECK(profile::overlaps[profile::kOverlapPartial] == 1);
  uint64_t loads_off = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) loads_off += profile::loads[i].count;
  CHECK(loads_off == loads);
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
