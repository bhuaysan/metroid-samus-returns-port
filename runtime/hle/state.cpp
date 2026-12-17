// The image's identity (state.h). The rest of the savestate core comes with its own ticket
// (#28, row 27); nothing else that state.h declares is defined yet.
#include "state.h"

#include <stddef.h>

#include "../guest/ranges.h"

namespace {

uint64_t fnv(uint64_t h, const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

}  // namespace

uint64_t state_image_hash(const Image& image) {
  // Every range below the stub area is one of the image's segments.
  uint64_t h = fnv(0xCBF29CE484222325ull, &image.entry, 4);
  for (uint32_t i = 0; i < guest_range_count(); ++i) {
    uint32_t addr = 0, len = 0;
    bool writable = false;
    guest_range_get(i, &addr, &len, &writable);
    if (addr >= kStubBase) continue;
    h = fnv(h, &addr, 4);
    h = fnv(h, &len, 4);
    h = fnv(h, reinterpret_cast<const void*>(addr), len);
  }
  return h;
}
