// pica-replay's stand-in for the app's frame queue (#272): before record k of a recording is
// replayed, it and the records after it are given to whoever plans them ahead, the later ones
// read into buffers of their own that stay until those records were replayed. A record that
// cannot be read is left to the replay, which reads it in its turn and says why.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct RecordAhead {
  static constexpr uint32_t kAhead = 2;  // records past the one replayed: the app's ring

  uint8_t* buffer[kAhead + 1] = {};
  uint32_t given = 0;  // records before this one have been given
  bool any = false;

  ~RecordAhead() {
    for (uint8_t* b : buffer) free(b);
  }

  // `index` stands behind record k's entry and stays there; `frame` is that record, read.
  // give(record, size, number) is called once for each record, in order.
  template <class F>
  void before(FILE* data, FILE* index, const uint8_t* frame, uint32_t size, uint32_t k, F give) {
    if (!any || given <= k) give(frame, size, k), given = k + 1, any = true;
    const long here = ftell(index);
    for (uint32_t d = 1; d <= kAhead; ++d) {
      const uint32_t j = k + d;
      if (j < given) continue;
      uint8_t entry[16];
      if (fseek(index, here + long(16 * (d - 1)), SEEK_SET) != 0 || fread(entry, 1, 16, index) != 16)
        break;
      uint32_t bytes = 0;
      uint64_t at = 0;
      for (int i = 7; i >= 4; --i) bytes = bytes << 8 | entry[i];
      for (int i = 15; i >= 8; --i) at = at << 8 | entry[i];
      uint8_t*& b = buffer[j % (kAhead + 1)];
      uint8_t* grown = static_cast<uint8_t*>(realloc(b, bytes));
      if (grown == nullptr) break;
      b = grown;
      if (bytes < 16 || fseek(data, long(at), SEEK_SET) != 0 || fread(b, 1, bytes, data) != bytes)
        break;
      give(b, bytes, j);
      given = j + 1;
    }
    fseek(index, here, SEEK_SET);
  }
};
