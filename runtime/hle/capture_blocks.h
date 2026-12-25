// Which of a page's 32-byte blocks differ between two copies of it, in one pass (capture.cpp,
// record_changes; issue #283). Most pages the compare looks at are equal, so the NEON loop only
// ORs the differences together and moves the result to a core register once per 256 bytes.
#ifndef RUNTIME_HLE_CAPTURE_BLOCKS_H_
#define RUNTIME_HLE_CAPTURE_BLOCKS_H_

#include <stdint.h>
#include <string.h>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

namespace capture_blocks {

constexpr uint32_t kPage = 0x1000, kBlock = 32;
constexpr uint32_t kWords = kPage / kBlock / 32;   // the mask's words: bit b of word b / 32

// The reference: one memcmp a block. Sets mask (bit b: block b differs) and returns whether any
// bit is set.
inline bool changed_scalar(const uint8_t* now, const uint8_t* had, uint32_t mask[kWords]) {
  uint32_t any = 0;
  for (uint32_t w = 0; w < kWords; ++w) {
    uint32_t bits = 0;
    for (uint32_t i = 0; i < 32; ++i) {
      const uint32_t at = (w * 32 + i) * kBlock;
      if (memcmp(now + at, had + at, kBlock) != 0) bits |= 1u << i;
    }
    mask[w] = bits;
    any |= bits;
  }
  return any != 0;
}

#ifdef __ARM_NEON

// The difference of the 32 bytes at now and had: zero where they are equal.
inline uint64x2_t block_diff(const uint8_t* now, const uint8_t* had) {
  const uint64_t* a = reinterpret_cast<const uint64_t*>(__builtin_assume_aligned(now, kBlock));
  const uint64_t* b = reinterpret_cast<const uint64_t*>(__builtin_assume_aligned(had, kBlock));
  return vorrq_u64(veorq_u64(vld1q_u64(a), vld1q_u64(b)),
                   veorq_u64(vld1q_u64(a + 2), vld1q_u64(b + 2)));
}
inline bool nonzero(uint64x2_t v) {
  const uint32x2_t d = vreinterpret_u32_u64(vorr_u64(vget_low_u64(v), vget_high_u64(v)));
  return vget_lane_u32(vpmax_u32(d, d), 0) != 0;
}

// Both pointers must be aligned to kBlock (a guest page and the shadow are). The prefetch
// distance is a choice, not tuned: six of the A55's 64-byte lines ahead in each stream.
inline bool changed(const uint8_t* now, const uint8_t* had, uint32_t mask[kWords]) {
  constexpr uint32_t kChunk = 8 * kBlock;   // 8 blocks: one byte of the mask
  constexpr uint32_t kAheadBytes = 384;
  uint32_t any = 0;
  for (uint32_t w = 0; w < kWords; ++w) {
    uint32_t bits = 0;
    for (uint32_t c = 0; c < 4; ++c) {
      const uint32_t at = (w * 4 + c) * kChunk;
      // A prefetch never faults, also past the page's end.
      for (uint32_t line = 0; line < kChunk; line += 64) {
        __builtin_prefetch(reinterpret_cast<const void*>(uintptr_t(now) + at + kAheadBytes + line));
        __builtin_prefetch(reinterpret_cast<const void*>(uintptr_t(had) + at + kAheadBytes + line));
      }
      const uint8_t* a = now + at;
      const uint8_t* b = had + at;
      const uint64x2_t d0 = block_diff(a, b), d1 = block_diff(a + 32, b + 32);
      const uint64x2_t d2 = block_diff(a + 64, b + 64), d3 = block_diff(a + 96, b + 96);
      const uint64x2_t d4 = block_diff(a + 128, b + 128), d5 = block_diff(a + 160, b + 160);
      const uint64x2_t d6 = block_diff(a + 192, b + 192), d7 = block_diff(a + 224, b + 224);
      const uint64x2_t all = vorrq_u64(vorrq_u64(vorrq_u64(d0, d1), vorrq_u64(d2, d3)),
                                       vorrq_u64(vorrq_u64(d4, d5), vorrq_u64(d6, d7)));
      if (__builtin_expect(!nonzero(all), 1)) continue;
      const uint64x2_t d[8] = {d0, d1, d2, d3, d4, d5, d6, d7};
      for (uint32_t i = 0; i < 8; ++i)
        if (nonzero(d[i])) bits |= 1u << (c * 8 + i);
    }
    mask[w] = bits;
    any |= bits;
  }
  return any != 0;
}

#else

inline bool changed(const uint8_t* now, const uint8_t* had, uint32_t mask[kWords]) {
  return changed_scalar(now, had, mask);
}

#endif

}  // namespace capture_blocks

#endif  // RUNTIME_HLE_CAPTURE_BLOCKS_H_
