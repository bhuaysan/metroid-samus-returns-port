// capture_blocks::changed (runtime/hle/capture_blocks.h, the NEON compare of record_changes)
// against its scalar reference on equal pages, a difference in every byte of a page and random
// pages. Built with the guest's compiler and run under qemu-arm (tests/guest/run.sh). Prints
// "PASS capture_blocks" (exit 0) or "FAIL capture_blocks <case>" (exit 1).
#include <stdio.h>
#include <string.h>

#include "../../runtime/hle/capture_blocks.h"

#ifndef __ARM_NEON
#error "the test is of the NEON compare"
#endif

namespace {

using namespace capture_blocks;

alignas(64) uint8_t g_now[kPage + kBlock], g_had[kPage + kBlock];

uint32_t g_seed = 0x2545F491u;
uint32_t rnd() {   // xorshift32
  g_seed ^= g_seed << 13;
  g_seed ^= g_seed >> 17;
  g_seed ^= g_seed << 5;
  return g_seed;
}

// Both compares of the pages at offset `off` of the two buffers (0 or kBlock: the alignment the
// compare asks for, not more).
bool same(uint32_t off, const char* what, uint32_t n) {
  uint32_t got[kWords], want[kWords];
  memset(got, 0xA5, sizeof got);
  const bool a = changed(g_now + off, g_had + off, got);
  const bool b = changed_scalar(g_now + off, g_had + off, want);
  if (a == b && memcmp(got, want, sizeof got) == 0) return true;
  printf("FAIL capture_blocks %s %u offset %u\n", what, unsigned(n), unsigned(off));
  return false;
}

void fill(uint32_t off) {
  for (uint32_t i = 0; i < sizeof g_now; ++i) g_now[i] = uint8_t(rnd());
  memcpy(g_had, g_now, sizeof g_had);
  // Bytes outside the compared page differ: they must set no bit.
  if (off != 0) g_now[off - 1] ^= 1;
  if (off == 0) g_now[kPage] ^= 1;
}

}  // namespace

int main() {
  for (uint32_t off = 0; off <= kBlock; off += kBlock) {
    fill(off);
    if (!same(off, "equal", 0)) return 1;
    for (uint32_t at = 0; at < kPage; ++at) {   // one differing bit, in every byte
      const uint8_t bit = uint8_t(1u << (at & 7));
      g_now[off + at] ^= bit;
      if (!same(off, "byte", at)) return 1;
      g_now[off + at] ^= bit;
    }
    for (uint32_t n = 0; n < 4000; ++n) {
      fill(off);
      const uint32_t changes = n % 4 == 0 ? rnd() % 4096 : 1 + rnd() % 8;
      for (uint32_t i = 0; i < changes; ++i) {
        const uint32_t at = off + rnd() % kPage;
        if (n & 1) g_now[at] ^= uint8_t(1 + rnd() % 255);
        else g_had[at] ^= uint8_t(1 + rnd() % 255);
      }
      if (!same(off, "random", n)) return 1;
    }
    for (uint32_t i = 0; i < kPage; ++i) g_now[off + i] = uint8_t(~g_had[off + i]);
    if (!same(off, "all", 0)) return 1;
  }
  puts("PASS capture_blocks");
  return 0;
}
