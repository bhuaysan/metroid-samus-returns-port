// The content numbers of the replay's memory (runtime/pica/replay/content.h): equal numbers only
// for equal bytes.
#include <vector>

#include "content.h"
#include "pica_test.h"

namespace {

constexpr uint32_t kA = 0x18000000, kB = 0x18100000, kC = 0x18200000, kSize = 0x1000;

}  // namespace

int main() {
  std::vector<uint8_t> vram(pica::kVramBytes, 0);
  content::Store s;
  content::Memory m;
  m.vram = vram.data();
  s.reset(m);
  // Unwritten memory is named by its place.
  CHECK(s.number(kA, kSize) == s.number(kA, kSize));
  CHECK(s.number(kA, kSize) != s.number(kB, kSize));
  // A fill: equal words, equal numbers, also in two records and read in part.
  const std::vector<uint8_t> ff(kSize, 0xFF), zero(kSize, 0);
  s.write_bytes(kA, kSize, ff.data());
  s.write_bytes(kB, kSize / 2, ff.data());
  s.write_bytes(kB + kSize / 2, kSize / 2, ff.data());
  CHECK(s.number(kA, kSize) == s.number(kB, kSize));
  CHECK(s.number(kA + 256, 512) == s.number(kB + 1024, 512));
  s.write_bytes(kB, kSize, zero.data());
  CHECK(s.number(kA, kSize) != s.number(kB, kSize));
  // A number over a whole range, and a copy of it.
  s.write(kA, kSize, 77);
  CHECK(s.number(kA, kSize) == 77);
  s.copy(kB, kA, kSize);
  CHECK(s.number(kB, kSize) == 77);
  CHECK(s.number(kB, kSize / 2) == s.number(kA, kSize / 2));
  CHECK(s.number(kB, kSize / 2) != s.number(kA + kSize / 2, kSize / 2));
  // A write into part of it changes it; the same write into the other makes them equal again.
  s.write(kA + 512, 256, 5);
  CHECK(s.number(kA, kSize) != 77);
  CHECK(s.number(kA, kSize) != s.number(kB, kSize));
  s.write(kB + 512, 256, 5);
  CHECK(s.number(kA, kSize) == s.number(kB, kSize));
  s.write(kB + 512, 256, 6);
  CHECK(s.number(kA, kSize) != s.number(kB, kSize));
  // Lines copied with gaps: equal when the gaps' bytes are equal too.
  s.reset(m);
  s.write(kC, 512, 9);
  for (uint32_t line = 0; line < 4; ++line) {
    s.copy(kA + 256 * line, kC + 128 * line, 128);
    s.copy(kB + 256 * line, kC + 128 * line, 128);
  }
  CHECK(s.number(kA, kSize) == s.number(kB, kSize));
  vram[kB - kA + 200] = 1;  // a byte of a gap
  s.reset(m);
  s.write(kC, 512, 9);
  s.copy(kA, kC, 128);
  s.copy(kB, kC, 128);
  CHECK(s.number(kA, kSize) != s.number(kB, kSize));
  // GL holds the gap's bytes: they are not read, and the two are not proven equal.
  vram[kB - kA + 200] = 0;
  m.pending = [](void*, uint32_t, uint32_t) { return true; };
  s.reset(m);
  s.write(kC, 512, 9);
  s.copy(kA, kC, 128);
  s.copy(kB, kC, 128);
  CHECK(s.number(kA, kSize) != s.number(kB, kSize));
  // MEMORY records: read back as written; the same bytes again change nothing.
  m.pending = nullptr;
  s.reset(m);
  uint8_t bytes[64], out[64];
  for (int i = 0; i < 64; ++i) bytes[i] = uint8_t(i);
  s.write_bytes(kA, 64, bytes);
  const uint64_t n = s.number(kA, 64);
  CHECK(s.read(kA, 64, out) && memcmp(out, bytes, 64) == 0);
  CHECK(s.read(kA + 3, 5, out) && memcmp(out, bytes + 3, 5) == 0);
  s.write_bytes(kA, 64, bytes);
  CHECK(s.number(kA, 64) == n);
  std::vector<uint8_t> other(bytes, bytes + 64);  // a record's bytes stay as they are
  other[9] = 200;
  s.write_bytes(kA, 64, other.data());
  CHECK(s.number(kA, 64) != n);
  // Bytes a number stands for cannot be read.
  s.write(kA, 16, 3);
  CHECK(!s.read(kA, 64, out));
  CHECK(s.unique() != s.unique());
  // One byte anywhere in a large range changes its hash.
  std::vector<uint8_t> large(1000, 7);
  const uint64_t h = content::hash(1, large.data(), large.size());
  for (size_t i = 0; i < large.size(); ++i) {
    large[i] = 8;
    CHECK(content::hash(1, large.data(), large.size()) != h);
    large[i] = 7;
  }
  return pass("content");
}
