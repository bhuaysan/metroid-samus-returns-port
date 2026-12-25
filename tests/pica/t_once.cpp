// Draw two buffers of equal content once (runtime/pica/replay/once.h): the plan of synthetic
// frames of two eyes (once_test.h). No GL: g_once.cpp replays the same kind of frames.
#include <vector>

#include "once.h"
#include "once_test.h"

namespace {

using namespace ot;

struct Memory {
  std::vector<uint8_t> vram = std::vector<uint8_t>(pica::kVramBytes, 0);
  std::vector<uint8_t> linear = std::vector<uint8_t>(0x08000000, 0);
  content::Memory view() const {
    content::Memory m;
    m.vram = vram.data();
    m.linear = linear.data();
    return m;
  }
};

once::Plan plan_of(Eyes& e, const std::vector<once::Owed>& owed = {}) {
  static Memory memory;
  static once::Planner planner;
  const std::vector<uint8_t> r = e.record(0);
  once::Plan p;
  const pica::Gpu gpu;
  planner.plan(r.data(), uint32_t(r.size()), gpu, memory.view(), false, owed, &p);
  if (planner.refusal() != nullptr) printf("refused: %s\n", planner.refusal());
  return p;
}

uint32_t swaps(const once::Plan& p) {
  uint32_t n = 0;
  for (const once::Restore& r : p.restores) n += r.swap;
  return n;
}

// Two draws of each eye.
void plain(Eyes& e) {
  e.both(0, 10, 10);
  e.both(1, 30, 40);
}

}  // namespace

int main() {
  {  // identical eyes: the second eye's draws are left out, its two buffers restored
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    const once::Plan p = plan_of(e);
    CHECK(p.draws == 4 && p.skipped == 2);
    // Still the first eye's content at the end: nothing is copied, both stay owed.
    CHECK(p.restores.empty() && p.redirects.empty() && p.owed.size() == 2);
    CHECK(!p.owed[0].depth || !p.owed[1].depth);
  }
  {  // the first eye's colour filled after: its GL buffer is handed over
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.transfer(kColour[0], kOut[0]);
    e.transfer(kColour[1], kOut[1]);
    e.fill(kColour[0], 0);
    const once::Plan p = plan_of(e);
    CHECK(p.skipped == 2 && p.redirects.size() == 1 && p.redirects[0].source == kColour[0]);
    CHECK(p.restores.size() == 1 && swaps(p) == 1 && p.owed.size() == 1 && p.owed[0].depth);
  }
  {  // each MEMORY record: whether it is one word repeated
    Eyes e;
    e.vertices();
    e.fill(kColour[0], 0x11223344);
    e.draw(0, 10, 10);
    const once::Plan p = plan_of(e);
    CHECK(p.one_word == std::vector<uint8_t>({0, 0, 1}));
  }
  {  // what a frame left owed: overwritten, taken from the first, or restored before it changes
    const std::vector<once::Owed> owed = {{kColour[0], kColour[1], kDrawW, kDrawH, false}};
    Eyes filled;
    filled.fill(kColour[1], 0);
    filled.fill(kColour[0], 1);
    once::Plan p = plan_of(filled, owed);
    CHECK(p.restores.empty() && p.owed.empty());
    Eyes shown;
    shown.transfer(kColour[1], kOut[1]);
    p = plan_of(shown, owed);
    CHECK(p.redirects.size() == 1 && p.restores.empty() && p.owed.size() == 1);
    Eyes moved;
    moved.fill(kColour[0], 1);
    moved.transfer(kColour[1], kOut[1]);
    p = plan_of(moved, owed);
    // Handed over just before the fill of the first buffer changes it.
    CHECK(p.restores.size() == 1 && p.restores[0].event == 1 && p.restores[0].swap && p.owed.empty());
    Eyes read;
    read.vertices();
    read.draw(0, 10, 10, kColour[1]);
    p = plan_of(read, owed);
    CHECK(p.restores.size() == 1 && p.owed.empty() && p.skipped == 0);
  }
  {  // one uniform differs
    Eyes e;
    e.vertices();
    e.clear();
    e.both(0, 10, 10);
    e.draw(0, 30, 40);
    e.draw(1, 31, 40);
    CHECK(plan_of(e).skipped == 0);
  }
  {  // one vertex byte changes between the eyes' lists; the same bytes again change nothing
    for (int shade = 0; shade < 2; ++shade) {
      Eyes e;
      e.vertices();
      e.clear();
      e.draw(0, 10, 10);
      e.end_list();
      e.vertices(uint8_t(shade));
      e.draw(1, 10, 10);
      const once::Plan p = plan_of(e);
      CHECK(p.skipped == (shade == 0 ? 1u : 0u));
    }
  }
  {  // each eye's vertices in a place of its own: the same bytes are the same, others are not
    for (int shade = 0; shade < 2; ++shade) {
      Eyes e;
      e.vertices();
      e.vertices(uint8_t(shade), 0x400);
      e.clear();
      e.draw(0, 10, 10);
      e.vertex_offset = 0x400;
      e.draw(1, 10, 10);
      CHECK(plan_of(e).skipped == (shade == 0 ? 1u : 0u));
    }
  }
  {  // copies of equal buffers are equal textures; the eyes sample each other's
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.copy(kColour[0], kTex[0]);
    e.copy(kColour[1], kTex[1]);
    e.draw(0, 50, 50, kTex[1]);
    e.draw(1, 50, 50, kTex[0]);
    const once::Plan p = plan_of(e);
    CHECK(p.skipped == 3 && p.redirects.size() == 1);
  }
  {  // one texture differs: each eye its own place, never written
    Eyes e;
    e.vertices();
    e.clear();
    e.draw(0, 10, 10, kTex[0]);
    e.draw(1, 10, 10, kTex[1]);
    CHECK(plan_of(e).skipped == 0);
  }
  {  // the start content differs
    Eyes e;
    e.vertices();
    e.clear(0x202020FF, 0x212020FF);
    plain(e);
    CHECK(plan_of(e).skipped == 0);
  }
  {  // no fill: nothing proves the start equal
    Eyes e;
    e.vertices();
    plain(e);
    CHECK(plan_of(e).skipped == 0);
  }
  {  // the second buffer read in the middle: restored there; what follows differs and is drawn
    Eyes e;
    e.vertices();
    e.clear();
    e.both(0, 10, 10);
    e.draw(0, 60, 60, kColour[1]);  // samples the right eye's buffer itself
    e.draw(1, 60, 60, kColour[0]);  // which now samples a buffer that has parted
    e.both(1, 30, 40);
    const once::Plan p = plan_of(e);
    CHECK(p.skipped == 1);
    CHECK(p.restores.size() == 2);
  }
  {  // a copy taken from the first buffer, which then moves on; the second is read later
    Eyes e;
    e.vertices();
    e.clear();
    e.both(0, 10, 10);
    e.copy(kColour[1], kTex[1]);
    e.draw(0, 60, 60);
    e.transfer(kColour[1], kOut[1]);
    const once::Plan p = plan_of(e);
    CHECK(p.skipped == 1 && p.redirects.size() == 1 && p.restores.size() == 2);
  }
  {  // the eyes part, are filled again and are equal again
    Eyes e;
    e.vertices();
    e.clear();
    e.both(0, 10, 10);
    e.copy(kColour[1], kTex[1]);
    e.draw(0, 30, 40);
    e.draw(1, 90, 40);
    e.transfer(kColour[1], kOut[1]);
    e.clear();
    e.both(1, 30, 40);
    const once::Plan p = plan_of(e);
    CHECK(p.skipped == 2 && p.redirects.size() >= 1);
  }
  {  // draws not flushed before a switch: nothing
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.l.put(0x11D, kColour[0] >> 3);
    e.l.draw();
    CHECK(plan_of(e).skipped == 0);
  }
  return pass("once");
}
