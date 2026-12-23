// Draw-once's plans made ahead on their own thread (runtime/pica/replay/once_ahead.h, #272):
// those of synthetic frames of two eyes (once_test.h) are the ones made where they are taken,
// however far ahead the records are given, and a record given out of turn ends the planning.
// No GL; also built with ThreadSanitizer (run.sh).
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>

#include <vector>

#include "once_ahead.h"
#include "once_test.h"

namespace {

using namespace ot;

constexpr uint32_t kLinearBytes = 0x08000000;

std::vector<uint8_t> frame(uint32_t k) {
  Eyes e;
  e.vertices();
  if (k % 4 != 3) e.clear();
  e.both(0, 10 + int(k % 7), 10);
  e.both(1, 30, 40);
  if (k % 5 == 2) e.draw(0, 60, 60);  // the eyes part
  e.transfer(kColour[0], kOut[0]);
  e.transfer(kColour[1], kOut[1]);
  return e.record(k);
}

bool equal(const once::Made& a, const once::Made& b) {
  if (a.refusal != b.refusal || a.plan.skip != b.plan.skip || a.plan.draws != b.plan.draws ||
      a.plan.one_word != b.plan.one_word || a.plan.restores.size() != b.plan.restores.size() ||
      a.plan.redirects.size() != b.plan.redirects.size() ||
      a.plan.owed.size() != b.plan.owed.size() || a.owed_before.size() != b.owed_before.size())
    return false;
  for (size_t i = 0; i < a.plan.restores.size(); ++i)
    if (a.plan.restores[i].event != b.plan.restores[i].event ||
        a.plan.restores[i].to != b.plan.restores[i].to)
      return false;
  return true;
}

}  // namespace

int main() {
  uint8_t* vram = static_cast<uint8_t*>(calloc(pica::kVramBytes, 1));
  uint8_t* linear = static_cast<uint8_t*>(calloc(kLinearBytes, 1));
  CHECK(vram != nullptr && linear != nullptr);
  std::vector<std::vector<uint8_t>> frames;
  for (uint32_t k = 0; k < 60; ++k) frames.push_back(frame(k + 10));
  const auto at = [&](uint32_t k) { return frames[k - 10].data(); };
  const auto size = [&](uint32_t k) { return uint32_t(frames[k - 10].size()); };

  std::vector<once::Made> here(frames.size());
  uint32_t skipped = 0;
  {
    once::Ahead a;
    CHECK(a.open(pica::Gpu(), vram, linear, kLinearBytes, 10));
    for (uint32_t k = 10; k < 70; ++k) {
      a.submit(at(k), size(k), k);  // without a thread: nothing
      a.take(at(k), size(k), k, &here[k - 10]);
      skipped += here[k - 10].plan.skipped;
    }
  }
  CHECK(skipped != 0);

  // Ahead by none, by some, by more than there are places, and repeated.
  for (uint32_t lead : {0u, 1u, 2u, 3u, 9u}) {
    once::Ahead a;
    a.start();
    CHECK(a.open(pica::Gpu(), vram, linear, kLinearBytes, 10));
    once::Made made;
    for (uint32_t k = 10; k < 70; ++k) {
      for (uint32_t j = k; j <= k + lead && j < 70; ++j) a.submit(at(j), size(j), j);
      a.submit(at(k), size(k), k);
      a.take(at(k), size(k), k, &made);
      CHECK(equal(made, here[k - 10]));
    }
  }
  // Gone with records given and not taken: it waits for the thread and drops them.
  {
    once::Ahead a;
    a.start();
    CHECK(a.open(pica::Gpu(), vram, linear, kLinearBytes, 10));
    for (uint32_t k = 10; k < 14; ++k) a.submit(at(k), size(k), k);
  }
  {  // the thread asked onto one CPU is on it from its next record on, and plans the same
    cpu_set_t mine;
    CHECK(sched_getaffinity(0, sizeof mine, &mine) == 0);
    int cpu = 0;
    while (cpu < 31 && !CPU_ISSET(cpu, &mine)) ++cpu;
    once::Ahead a;
    a.start();
    CHECK(a.open(pica::Gpu(), vram, linear, kLinearBytes, 10));
    a.cpus(1u << cpu);
    once::Made made;
    a.submit(at(10), size(10), 10);
    a.take(at(10), size(10), 10, &made);
    CHECK(equal(made, here[0]));
    cpu_set_t its;
    CHECK(a.tid() != 0 && sched_getaffinity(a.tid(), sizeof its, &its) == 0);
    CHECK(CPU_COUNT(&its) == 1 && CPU_ISSET(cpu, &its));
    CHECK(sched_getaffinity(0, sizeof its, &its) == 0 && CPU_EQUAL(&its, &mine));
  }
  {  // a record taken out of turn: the feed is not where the replay is, every plan gives up
    once::Ahead a;
    a.start();
    CHECK(a.open(pica::Gpu(), vram, linear, kLinearBytes, 10));
    once::Made made;
    a.take(at(10), size(10), 10, &made);
    CHECK(made.refusal == nullptr);
    a.take(at(12), size(12), 12, &made);
    CHECK(made.refusal != nullptr && made.plan.skip.empty());
    a.take(at(11), size(11), 11, &made);
    CHECK(made.refusal != nullptr);
  }
  free(vram);
  free(linear);
  return pass("once_ahead");
}
