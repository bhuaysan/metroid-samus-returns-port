// The guest memory of a savestate: which ranges are stored, and how a load replaces this
// process's mappings by the saved ones over the reservation that load_image made. The file format
// around it is state.cpp's.
#include <stdio.h>
#include <string.h>

#include "../guest/ranges.h"
#include "ipc.h"
#include "state.h"

namespace {

// The ranges read-only to the game whose bytes the HLE writes; they are stored like a writable
// range's: the configuration page and the shared page (hle_init; guest.h kConfigPage,
// kSharedPage), VRAM (ipc.h; GSP's RequestDMA copies into it), and a memory block mapped
// read-only in the shared-block area (svc_memory.cpp MapMemoryBlock: HID's, which
// hid_input_frame writes).
bool hle_written(uint32_t addr, uint32_t len) {
  return (addr == kConfigPage && len == 2 * kPage) || (addr == kVram && len == kVramSize) ||
         (addr >= 0x10000000u && addr < 0x14000000u && len <= 0x14000000u - addr);
}

bool overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen) {
  return uint64_t(a) < uint64_t(b) + blen && uint64_t(b) < uint64_t(a) + alen;
}

char g_why[160];

// Whether this process has the range (read before guest_range_clear, while the table is still
// this process's). One it lacks - a heap the game committed, a block it mapped - is mapped anew;
// one it has keeps its mapping and its protection (the image's segments may be executable, which
// the range table does not record), and only its bytes are replaced.
bool here(const StateRange& r) {
  for (uint32_t i = 0; i < guest_range_count(); ++i) {
    uint32_t addr = 0, len = 0;
    bool writable = false;
    guest_range_get(i, &addr, &len, &writable);
    if (addr == r.addr) return true;
  }
  return false;
}

struct OldRange {
  uint32_t addr, len, permission, state;
};

}  // namespace

uint32_t memory_state_ranges(StateRange* out) {
  const uint32_t n = guest_range_count();
  for (uint32_t i = 0; i < n; ++i) {
    bool writable = false;
    guest_range_get(i, &out[i].addr, &out[i].len, &writable);
    out[i].writable = writable;
    out[i].contents = writable || hle_written(out[i].addr, out[i].len);
  }
  return n;
}

const char* memory_state_check(const StateRange* r, uint32_t n) {
  if (n > kMaxRanges) return "more ranges than the table holds";
  for (uint32_t i = 0; i < n; ++i) {
    const StateRange& a = r[i];
    snprintf(g_why, sizeof g_why, "range 0x%08x+0x%x is malformed", unsigned(a.addr), unsigned(a.len));
    if (a.len == 0 || a.addr % kPage != 0 || a.len % kPage != 0 || a.addr < kGuestBase ||
        uint64_t(a.addr) + a.len > kGuestEnd || overlaps(a.addr, a.len, kStubBase, kStubSize) ||
        a.writable > 1 || a.contents != uint32_t(a.writable || hle_written(a.addr, a.len)))
      return g_why;
    for (uint32_t j = 0; j < i; ++j)
      if (overlaps(a.addr, a.len, r[j].addr, r[j].len)) return g_why;
  }
  // Every range this process has (the image, the stack, the thread-local blocks, the system
  // pages, VRAM) is in the state as it is here: nothing a run maps is ever removed but what
  // ControlMemory committed (svc_memory.cpp), and the image's own are compared by the hash.
  for (uint32_t i = 0; i < guest_range_count(); ++i) {
    uint32_t addr = 0, len = 0;
    bool writable = false;
    guest_range_get(i, &addr, &len, &writable);
    bool found = false;
    for (uint32_t j = 0; j < n; ++j)
      found |= r[j].addr == addr && r[j].len == len && (r[j].writable != 0) == writable;
    if (!found) {
      snprintf(g_why, sizeof g_why, "range 0x%08x+0x%x is mapped here but not in the state",
               unsigned(addr), unsigned(len));
      return g_why;
    }
  }
  return nullptr;
}

const char* memory_state_map(const StateRange* r, uint32_t n) {
  // Afterwards every range with contents is zero and writable; the caller copies the stored
  // pages in, then memory_state_seal gives each its protection.
  for (uint32_t j = 0; j < n; ++j) {
    const bool have = here(r[j]);
    bool ok = true;
    if (!have) ok = guest_range_fresh(r[j].addr, r[j].len);
    else if (r[j].contents && !r[j].writable) ok = guest_range_seal(r[j].addr, r[j].len, true);
    if (!ok) {
      snprintf(g_why, sizeof g_why, "cannot map 0x%08x+0x%x", unsigned(r[j].addr), unsigned(r[j].len));
      return g_why;
    }
    if (have && r[j].contents) memset(reinterpret_cast<void*>(r[j].addr), 0, r[j].len);
  }
  return nullptr;
}

const char* memory_state_seal(const StateRange* r, uint32_t n, uint32_t commit) {
  OldRange old[kMaxRanges];
  const uint32_t old_n = guest_range_count();
  for (uint32_t i = 0; i < old_n; ++i)
    guest_range_get_info(i, &old[i].addr, &old[i].len, &old[i].permission, &old[i].state);
  for (uint32_t j = 0; j < n; ++j) {
    const bool sealed = !here(r[j]) || (r[j].contents && !r[j].writable);
    if (sealed && !guest_range_seal(r[j].addr, r[j].len, r[j].writable != 0)) {
      snprintf(g_why, sizeof g_why, "cannot protect 0x%08x+0x%x", unsigned(r[j].addr), unsigned(r[j].len));
      return g_why;
    }
  }
  guest_range_clear();
  for (uint32_t j = 0; j < n; ++j) {
    uint32_t permission = r[j].writable ? kMemoryPermissionRW : kMemoryPermissionR;
    uint32_t state = (r[j].addr >= 0x10000000u && r[j].addr < 0x14000000u) ? kMemoryStateShared
                                                                           : kMemoryStatePrivate;
    for (uint32_t i = 0; i < old_n; ++i)
      if (old[i].addr == r[j].addr && old[i].len == r[j].len) {
        permission = old[i].permission;
        state = old[i].state;
        break;
      }
    guest_range_add(r[j].addr, r[j].len, r[j].writable != 0, permission, state);
  }
  guest_commit_set(commit);
  return nullptr;
}
