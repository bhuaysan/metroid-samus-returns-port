// SHA-256 (FIPS 180-4) for romtool and the app's import.
//
// Two compression functions with one result: the portable one, and on AArch64 one on the ARMv8
// Cryptography Extension's SHA-256 instructions (Arm ARM: SHA256H, SHA256H2, SHA256SU0,
// SHA256SU1; reached through the compiler's <arm_neon.h> intrinsics). The instructions are used
// only when the kernel reports them (AT_HWCAP HWCAP_SHA2) and a known-answer test on first use
// gives the portable code's digests; otherwise the portable code runs.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__) && defined(__linux__)
#include <arm_neon.h>
#include <sys/auxv.h>
#ifndef HWCAP_SHA2
#define HWCAP_SHA2 (1 << 6)  // linux/arch/arm64/include/uapi/asm/hwcap.h
#endif
#define ROMTOOL_SHA256_ARM 1
#endif

namespace sha256_detail {

inline constexpr uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

// Compresses `blocks` 64-byte blocks of p into h (h[0..3] = a..d, h[4..7] = e..h).
inline void compress_portable(uint32_t* h, const uint8_t* p, size_t blocks) {
  for (; blocks > 0; --blocks, p += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
      w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) |
             (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
    for (int i = 16; i < 64; ++i) {
      uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + S1 + ch + K[i] + w[i];
      uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
      uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + mj;
      hh = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
}

#ifdef ROMTOOL_SHA256_ARM
// The same compression on the SHA-256 instructions. SHA256H/SHA256H2 take the state as the
// vectors {a,b,c,d} and {e,f,g,h} and four schedule words plus constants; SHA256SU0/SU1 extend
// the schedule four words at a time: W[t..t+3] from W[t-16..t-1].
// Clang (the NDK) names the extension "sha2", GCC names it "+crypto" (its arm_neon.h gives the
// SHA-256 intrinsics under that name).
#if defined(__clang__)
#define ROMTOOL_TARGET_SHA2 __attribute__((target("sha2")))
#else
#define ROMTOOL_TARGET_SHA2 __attribute__((target("+crypto")))
#endif
ROMTOOL_TARGET_SHA2 inline void compress_arm(uint32_t* h, const uint8_t* p,
                                                         size_t blocks) {
  uint32x4_t abcd = vld1q_u32(h), efgh = vld1q_u32(h + 4);
  for (; blocks > 0; --blocks, p += 64) {
    const uint32x4_t abcd0 = abcd, efgh0 = efgh;
    uint32x4_t m[4];
    for (int i = 0; i < 4; ++i)
      m[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));  // big-endian words
    for (int i = 0; i < 16; ++i) {
      const uint32x4_t wk = vaddq_u32(m[i & 3], vld1q_u32(K + 4 * i));
      const uint32x4_t prev = abcd;
      abcd = vsha256hq_u32(abcd, efgh, wk);
      efgh = vsha256h2q_u32(efgh, prev, wk);
      if (i < 12)  // W[4(i+4)..] replaces W[4i..], which this group has used
        m[i & 3] = vsha256su1q_u32(vsha256su0q_u32(m[i & 3], m[(i + 1) & 3]), m[(i + 2) & 3],
                                   m[(i + 3) & 3]);
    }
    abcd = vaddq_u32(abcd, abcd0);
    efgh = vaddq_u32(efgh, efgh0);
  }
  vst1q_u32(h, abcd);
  vst1q_u32(h + 4, efgh);
}
#endif

using CompressFn = void (*)(uint32_t*, const uint8_t*, size_t);

// Known answer: both functions on the same 4 blocks of a fixed pattern from the same state.
inline bool agrees(CompressFn fn) {
  uint8_t data[256];
  for (int i = 0; i < 256; ++i) data[i] = uint8_t(i * 167 + 13);
  uint32_t a[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint32_t b[8];
  std::memcpy(b, a, sizeof a);
  compress_portable(a, data, 4);
  fn(b, data, 4);
  return std::memcmp(a, b, sizeof a) == 0;
}

// The compression the hashes use: chosen once, on first use.
inline CompressFn pick() {
#ifdef ROMTOOL_SHA256_ARM
  if ((getauxval(AT_HWCAP) & HWCAP_SHA2) != 0 && agrees(compress_arm)) return compress_arm;
#endif
  return compress_portable;
}

inline CompressFn& active() {
  static CompressFn fn = pick();
  return fn;
}

}  // namespace sha256_detail

// "arm" when the SHA-256 instructions are in use, else "portable" (romtool selftest prints it).
inline const char* sha256_engine() {
#ifdef ROMTOOL_SHA256_ARM
  if (sha256_detail::active() == sha256_detail::compress_arm) return "arm";
#endif
  return "portable";
}

class Sha256 {
 public:
  // portable = true forces the portable compression (the self-test's reference).
  explicit Sha256(bool portable = false)
      : fn_(portable ? sha256_detail::compress_portable : sha256_detail::active()) {}
  void update(const uint8_t* p, size_t n) {
    total_ += n;
    if (fill_ != 0) {
      const size_t take = std::min<size_t>(n, 64 - fill_);
      std::memcpy(block_.data() + fill_, p, take);
      fill_ += take;
      p += take;
      n -= take;
      if (fill_ < 64) return;
      fn_(h_.data(), block_.data(), 1);
      fill_ = 0;
    }
    if (n >= 64) {
      fn_(h_.data(), p, n / 64);
      p += n / 64 * 64;
      n %= 64;
    }
    std::memcpy(block_.data(), p, n);
    fill_ = n;
  }
  std::array<uint8_t, 32> digest() {
    const uint64_t bits = total_ * 8;
    uint8_t pad[72] = {0x80};
    const size_t padlen = (fill_ < 56 ? 56 : 120) - fill_;
    for (int i = 0; i < 8; ++i) pad[padlen + i] = uint8_t(bits >> (56 - 8 * i));
    update(pad, padlen + 8);
    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i)
      for (int j = 0; j < 4; ++j) out[i * 4 + j] = uint8_t(h_[i] >> (24 - 8 * j));
    return out;
  }

 private:
  sha256_detail::CompressFn fn_;
  std::array<uint32_t, 8> h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                             0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::array<uint8_t, 64> block_{};
  size_t fill_ = 0;
  uint64_t total_ = 0;
};
