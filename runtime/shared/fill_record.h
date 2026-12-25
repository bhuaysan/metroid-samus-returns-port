// Live boundary only. A FILL stands for one MEMORY record of a GX MemoryFill.
// Its payload is the VRAM address, byte count and a single repeated 32-bit word.
// The guest still writes VRAM. File captures keep the full MEMORY records.
#pragma once

#include <stdint.h>
#include <string.h>

namespace fill_record {

constexpr uint32_t kType = 6, kBytes = 20;

// The caller validated the range and its word alignment before planning the frame.
inline void expand(uint8_t* dst, const uint8_t* bytes, uint32_t size) {
  uint32_t word;
  memcpy(&word, bytes, sizeof word);
  for (uint32_t i = 0; i < size; i += 4) memcpy(dst + i, &word, sizeof word);
}

}  // namespace fill_record
