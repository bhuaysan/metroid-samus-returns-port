// runtime/hle/capture_predict.h on the host, under AddressSanitizer and UBSan where they link
// (tests/guest/run.sh): a game frame as long as the play's has a list for each of its intervals,
// and what is past the caps is not predicted and touches nothing.
#include <stdio.h>
#include <stdlib.h>

#include <memory>
#include <vector>

#include "capture_predict.h"

using capture_predict::kPagesPerSlot;
using capture_predict::List;
using capture_predict::Predictor;

#define CHECK(c) \
  do {           \
    if (!(c)) {  \
      printf("FAIL capture_predict.cpp:%d: %s\n", __LINE__, #c); \
      exit(1);   \
    }            \
  } while (0)

static const List* compare(Predictor& p, const std::vector<uint16_t>& written = {}) {
  return p.next(written.data(), uint32_t(written.size()));
}

static std::vector<uint16_t> pages(uint32_t from, uint32_t n) {
  std::vector<uint16_t> v;
  for (uint32_t i = 0; i < n; ++i) v.push_back(uint16_t(from + i));
  return v;
}

// Issue #309, in play: an even frame has 33 compares, an odd one 1, and the writes are in the
// interval after the 33rd, which ends at the odd frame's compare.
static void frame_of_33_compares() {
  auto p = std::make_unique<Predictor>();
  p->frame(0);
  for (uint32_t k = 0; k < 33; ++k) compare(*p);
  p->frame(1);
  compare(*p, pages(100, 3));
  p->frame(2);
  for (uint32_t k = 0; k < 32; ++k) compare(*p);
  const List* list = compare(*p);
  CHECK(list != nullptr && list->n == 3);
  CHECK(list->page[0] == 100 && list->page[1] == 101 && list->page[2] == 102);
}

// Compares past the last list: no list, and what their intervals wrote is on none.
static void more_compares_than_lists() {
  auto p = std::make_unique<Predictor>();
  constexpr uint32_t kCompares = capture_predict::kSlots + 6;
  p->frame(0);
  for (uint32_t k = 0; k < kCompares; ++k)
    CHECK((compare(*p, k > capture_predict::kSlots ? pages(7, 1) : pages(0, 0)) != nullptr) ==
          (k < capture_predict::kSlots));
  p->frame(2);
  for (uint32_t k = 0; k < kCompares; ++k) {
    const List* list = compare(*p);
    CHECK((list != nullptr) == (k < capture_predict::kSlots));
    CHECK(list == nullptr || list->n == 0);
  }
}

// More pages than a list holds, at once and by merging with what it held: the first ones in
// ascending order are kept.
static void more_pages_than_a_list_holds() {
  auto p = std::make_unique<Predictor>();
  p->frame(0);
  compare(*p);
  compare(*p, pages(1000, kPagesPerSlot + 88));   // interval 0 of an even frame
  p->frame(2);
  const List* list = compare(*p);
  CHECK(list != nullptr && list->n == kPagesPerSlot);
  CHECK(list->page[0] == 1000 && list->page[kPagesPerSlot - 1] == 1000 + kPagesPerSlot - 1);
  compare(*p, pages(0, kPagesPerSlot));           // as many other pages, all below
  p->frame(4);
  list = compare(*p);
  CHECK(list != nullptr && list->n == kPagesPerSlot);
  for (uint32_t i = 0; i < kPagesPerSlot; ++i) CHECK(list->page[i] == i);
}

int main() {
  frame_of_33_compares();
  more_compares_than_lists();
  more_pages_than_a_list_holds();
  printf("PASS capture_predict\n");
  return 0;
}
