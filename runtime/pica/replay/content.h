// The content numbers of the replay's memory within one frame (once.h, #262): a number stands
// for the bytes of a range, so that equal numbers mean equal bytes. No GL.
//
// What the frame has not written is memory as it stands at the frame's start, named by its
// address. What it writes is a piece: a number for a whole range (a draw's target, a transfer's
// output), one 32-bit word repeated (a MemoryFill's records), or the bytes of a MEMORY record.
// A copy moves pieces, so a copy of equal content has an equal number wherever it lies.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <utility>

namespace content {

// 64-bit hashing by a 64 x 64 -> 128 bit multiply, folded. Numbers are compared only within a
// frame, so nothing about it needs to be stable.
uint64_t mix(uint64_t a, uint64_t b);
uint64_t hash(uint64_t seed, const void* data, size_t size);

// Where the bytes of the frame's start come from: VRAM (pica::kVramPhysical on) and the linear
// heap (the start of FCRAM). `pending` (or nullptr) is true when the range's bytes are not all in
// memory yet (GL holds them): they are then named by address, never by content.
struct Memory {
  const uint8_t* vram = nullptr;
  const uint8_t* linear = nullptr;
  bool (*pending)(void* ctx, uint32_t addr, uint32_t size) = nullptr;
  void* ctx = nullptr;
};

class Store {
 public:
  // Gaps between pieces are hashed by content up to this many bytes a range (a texture that a
  // TextureCopy filled with gaps: 240 x 400 in 256 x 512 leaves 140 KiB); above, by address.
  static constexpr uint32_t kGapBytes = 256u << 10;

  // A new frame: nothing written.
  void reset(const Memory& memory);

  // The whole range [addr, addr + size) now holds content `n`.
  void write(uint32_t addr, uint32_t size, uint64_t n);
  // A MEMORY record's bytes (kept by pointer: they live as long as the frame). True when they
  // are one 32-bit word repeated.
  bool write_bytes(uint32_t addr, uint32_t size, const uint8_t* bytes);
  // A word-aligned range filled with a single repeated word.
  void write_word(uint32_t addr, uint32_t size, uint32_t word);
  // [dst, dst + size) takes the content of [src, src + size); the two do not overlap.
  void copy(uint32_t dst, uint32_t src, uint32_t size);

  // The number of the range's content.
  uint64_t number(uint32_t addr, uint32_t size);
  // The range's bytes into `out` when they are all known (memory's or MEMORY records'), else
  // false: a draw, a transfer or a fill-like piece made some of them, or GL holds them.
  bool read(uint32_t addr, uint32_t size, uint8_t* out) const;
  // A number equal to no other of this frame.
  uint64_t unique();

 private:
  enum Kind : uint8_t { kNumber, kWord, kBytes };
  struct Piece {
    uint32_t end = 0;
    Kind kind = kNumber;
    // kNumber: n is a number for `len` bytes of which this piece starts at `off`. kWord: n is
    // the repeated word. kBytes: n names the record, `bytes` is at the piece's start.
    uint64_t n = 0;
    uint32_t off = 0, len = 0;
    const uint8_t* bytes = nullptr;
  };
  const uint8_t* at(uint32_t addr, uint32_t size) const;
  // Calls f(address, length, bytes or nullptr, repeated word) over the parts of the range in
  // order; false when a part's bytes are not known or f() is.
  template <class F>
  bool visit(uint32_t addr, uint32_t size, F f) const;
  // The range holds exactly `bytes`.
  bool same(uint32_t addr, uint32_t size, const uint8_t* bytes) const;
  // Removes what the pieces hold of [addr, end).
  void cut(uint32_t addr, uint32_t end);
  static void advance(Piece& p, uint32_t by);
  // The piece that stands for the unwritten bytes [addr, addr + size), by content when `bytes`.
  Piece gap(uint32_t addr, uint32_t size, bool by_content);

  Memory memory_;
  std::map<uint32_t, Piece> pieces_;  // by start, not overlapping
  std::map<std::pair<uint32_t, uint32_t>, Piece> gaps_;
  uint64_t unique_ = 0;
};

}  // namespace content
