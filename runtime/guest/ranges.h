// The range table of loader.cpp: the mapped guest ranges, their protection and the committed
// byte count. Not in guest.h: entry.s and the patcher never need it.
#ifndef RUNTIME_GUEST_RANGES_H
#define RUNTIME_GUEST_RANGES_H

#include <stdint.h>

constexpr uint32_t kMaxRanges = 256;   // loader.cpp's table
uint32_t guest_range_count();
void guest_range_get(uint32_t i, uint32_t* addr, uint32_t* len, bool* writable);
// Map [addr, addr + len) as fresh zero pages, readable and writable, over the reservation
// (mmap MAP_FIXED: whatever was mapped there goes). The caller fills them, then gives them their
// protection with guest_range_seal. False when the kernel refuses.
bool guest_range_fresh(uint32_t addr, uint32_t len);
bool guest_range_seal(uint32_t addr, uint32_t len, bool writable);   // read-write or read-only
// The table itself: emptied, then refilled with guest_range_add in the caller's order.
void guest_range_clear();
void guest_commit_set(uint32_t total);

#endif  // RUNTIME_GUEST_RANGES_H
