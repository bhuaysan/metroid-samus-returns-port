// svc 0x01 ControlMemory, 0x02 QueryMemory and 0x1F MapMemoryBlock.
// Operation word, regions and permissions: 3dbrew "Memory Management"
// (https://www.3dbrew.org/wiki/Memory_Management) and "Memory layout"
// (https://www.3dbrew.org/wiki/Memory_layout), both listed in docs/reference/SOURCES.md.
// Every shape of request outside what is implemented stops the process by name.
#include <stdio.h>
#include <sys/mman.h>

#include "../guest/ranges.h"
#include "handles.h"
#include "ipc.h"
#include "state.h"
#include "svc_handlers.h"

// The application's heap and linear heap, the shared-block area and the main stack are laid out
// as 3dbrew "Memory layout" (https://www.3dbrew.org/wiki/Memory_layout) describes. The linear heap
// is at 0x30000000 for a title that asks for kernel release 0x022c or later, else at 0x14000000
// (3dbrew "Memory Management"); this title asks for 0x0234 (docs/titles/msr.md, section 4).
constexpr uint32_t kHeapBase = 0x08000000, kHeapEnd = 0x10000000;
constexpr uint32_t kLinearBase = 0x30000000, kLinearEnd = 0x38000000;
constexpr uint32_t kSharedBase = 0x10000000, kSharedEnd = 0x14000000;   // MapMemoryBlock's area
static uint32_t g_linear_next = kLinearBase;   // linear allocations are handed out upwards

// Every linear allocation lies below this address (ipc.h).
uint32_t linear_heap_end() { return g_linear_next; }
// A savestate's load (state.h): where the next linear allocation goes, as the save found it.
void linear_heap_end_set(uint32_t end) { g_linear_next = end; }

namespace {
bool inside(uint32_t addr, uint32_t len, uint32_t base, uint32_t end) {   // never addr + len
  return base <= end && addr >= base && len <= end - base && addr - base <= end - base - len;
}
char g_state_why[128];
const char* state_why(const char* format, uint32_t a, uint32_t b) {
  snprintf(g_state_why, sizeof g_state_why, format, unsigned(a), unsigned(b));
  return g_state_why;
}
}  // namespace

// A savestate's load: what only the two calls below make is checked against what they could
// have made, before guest memory is touched. The caller has shown that every range this process
// has is in the state and that no range overlaps another or the stub area.
const char* memory_state_made_check(const StateRange* r, uint32_t n, const StateObject* objects,
                                    uint32_t objects_n, uint32_t linear_next, StateRange service) {
  // The linear heap's end: ControlMemory maps the next linear commit there (MAP_FIXED) and only
  // ever moves it up by whole pages from kLinearBase.
  if (linear_next < kLinearBase || linear_next > kLinearEnd || linear_next % kPage != 0)
    return state_why("the linear heap's end 0x%08x is not a page boundary of 0x%08x-0x38000000",
                     linear_next, kLinearBase);
  // Every memory block: its size bounds MapMemoryBlock's mapping, so it fits the area; mapped, the
  // block lies there and is the stored range MapMemoryBlock added (address, size, rights).
  for (uint32_t i = 0; i < objects_n; ++i) {
    const StateObject& o = objects[i];
    if (o.kind != uint32_t(ObjKind::memory_block)) continue;
    if (o.a == 0 || o.a % kPage != 0 || o.a > kSharedEnd - kSharedBase)
      return state_why("memory block %u has the size 0x%x", i, o.a);
    if (o.b == 0) continue;
    bool stored = false;
    for (uint32_t j = 0; j < n; ++j)
      stored |= r[j].addr == o.b && r[j].len == o.a && r[j].writable == uint32_t(o.c == 3);
    if (o.b % kPage != 0 || !inside(o.b, o.a, kSharedBase, kSharedEnd) || !stored)
      return state_why("memory block %u is mapped at 0x%08x, not at a stored range of the shared-block area",
                       i, o.b);
  }
  // A range this process lacks was made by a ControlMemory commit (the heap, or the linear heap
  // below its end) or by MapMemoryBlock (a mapped block's range).
  for (uint32_t j = 0; j < n; ++j) {
    bool here = false;
    for (uint32_t i = 0; i < guest_range_count(); ++i) {
      uint32_t addr = 0, len = 0;
      bool writable = false;
      guest_range_get(i, &addr, &len, &writable);
      here |= addr == r[j].addr && len == r[j].len && writable == (r[j].writable != 0);
    }
    if (here || inside(r[j].addr, r[j].len, kHeapBase, kHeapEnd) ||
        inside(r[j].addr, r[j].len, kLinearBase, linear_next) ||
        (service.len != 0 && r[j].addr == service.addr && r[j].len == service.len &&
         r[j].writable == service.writable))
      continue;
    bool block = false;
    for (uint32_t i = 0; i < objects_n; ++i)
      block |= objects[i].kind == uint32_t(ObjKind::memory_block) && objects[i].b == r[j].addr &&
               objects[i].a == r[j].len;
    if (!block)
      return state_why("range 0x%08x+0x%x is not one a run could have mapped", r[j].addr, r[j].len);
  }
  // A range a service says it mapped is in the state as it maps it: the service writes it.
  bool stored = service.len == 0;
  for (uint32_t j = 0; j < n; ++j)
    stored |= r[j].addr == service.addr && r[j].len == service.len && r[j].writable == service.writable;
  if (!stored) return state_why("range 0x%08x+0x%x, which a service mapped, is not in the state", service.addr, service.len);
  return nullptr;
}

// svc 0x01 ControlMemory. In: r0 operation, r1 addr0, r2 addr1, r3 size, r4 permissions.
// Out: r0 result, r1 address (3dbrew "Kernel ABI", https://www.3dbrew.org/wiki/Kernel_ABI).
void svc_control_memory(GuestCpu* cpu) {
  const uint32_t op = cpu->r[0];
  uint32_t addr = cpu->r[1];
  const uint32_t size = cpu->r[3];
  const uint32_t action = op & 0xFF;
  const bool linear = (op & 0x10000u) != 0;

  if ((op & ~0x100FFu) != 0 || (action != 1 && action != 3)) {
    hle_stop("ControlMemory operation 0x%08x", unsigned(op));
  }
  if (size == 0 || size % 0x1000 != 0) {
    hle_stop("ControlMemory size 0x%08x", unsigned(size));
  }

  if (action == 3) {  // commit
    const uint32_t perm = cpu->r[4];
    if (perm != 1 && perm != 3) {
      hle_stop("ControlMemory permissions %u", unsigned(perm));
    }
    const int prot = (perm == 3) ? (PROT_READ | PROT_WRITE) : PROT_READ;
    if (!linear) {
      // Never compute addr + size: the range test must not be able to overflow.
      if (addr % 0x1000 != 0 || addr < kHeapBase || size > kHeapEnd - kHeapBase ||
          addr > kHeapEnd - size) {
        hle_stop("ControlMemory heap range 0x%08x+0x%08x", unsigned(addr), unsigned(size));
      }
    } else {
      if (addr != 0) {
        hle_stop("ControlMemory linear at a fixed address 0x%08x", unsigned(addr));
      }
      addr = g_linear_next;
      if (size > kLinearEnd - addr) {
        hle_stop("ControlMemory linear heap exhausted");
      }
    }
    // The main stack sits at the top of the heap region; this is what protects it.
    if (!guest_range_free(addr, size)) {
      hle_stop("ControlMemory overlaps mapped memory at 0x%08x", unsigned(addr));
    }
    void* mapped = mmap(reinterpret_cast<void*>(addr), size, prot,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (reinterpret_cast<uint32_t>(mapped) != addr) {
      hle_stop("ControlMemory mmap failed");
    }
    guest_range_add(addr, size, perm == 3, perm, kMemoryStatePrivate);
    guest_commit_add(int32_t(size));
    cpu->r[0] = kResultSuccess;
    cpu->r[1] = addr;
    if (linear) g_linear_next += size;
  } else {  // free (action == 1)
    // Only the heap and the linear heap may be freed. Without this test the game could
    // "free" the program image or the system pages, which the loader also registered.
    if (!((addr >= kHeapBase && size <= kHeapEnd - kHeapBase && addr <= kHeapEnd - size) ||
          (addr >= kLinearBase && size <= kLinearEnd - kLinearBase &&
           addr <= kLinearEnd - size))) {
      hle_stop("ControlMemory free outside the heap 0x%08x+0x%08x", unsigned(addr),
               unsigned(size));
    }
    // Only memory this call committed: a range the loader registered is refused here.
    if (!guest_range_remove(addr, size)) {
      hle_stop("ControlMemory free of a range that was not committed 0x%08x+0x%08x",
               unsigned(addr), unsigned(size));
    }
    // Give the pages back to the reservation without munmap: a hole is something else
    // could be mapped into.
    mmap(reinterpret_cast<void*>(addr), size, PROT_NONE,
         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
    guest_commit_add(-int32_t(size));
    cpu->r[0] = kResultSuccess;
    cpu->r[1] = addr;
  }
}

// svc 0x02 QueryMemory. In: r2 address. Out: r0 result, r1 base, r2 size, r3 permission,
// r4 state, r5 page flags (3dbrew "SVC", https://www.3dbrew.org/wiki/SVC; the registers are
// 3dbrew "Kernel ABI", https://www.3dbrew.org/wiki/Kernel_ABI). It reads r2 only and writes no
// guest memory: the game's wrapper stores r1..r5 into MemoryInfo and PageInfo itself.
void svc_query_memory(GuestCpu* cpu) {
  const uint32_t addr = cpu->r[2];
  for (uint32_t i = 0; i < guest_range_count(); ++i) {
    uint32_t base = 0, len = 0, permission = 0, state = 0;
    guest_range_get_info(i, &base, &len, &permission, &state);
    if (addr >= base && addr - base < len) {
      cpu->r[0] = kResultSuccess;
      cpu->r[1] = base;
      cpu->r[2] = len;
      cpu->r[3] = permission;
      cpu->r[4] = state;
      // ASSUMPTION: every mapped range reports PageFlags 0 (neither LOCKED nor CHANGED);
      // 3dbrew "Memory Management" defines bits 0 and 1 only and no saved page says which
      // flags a process range has; flips if a saved page or the game expects LOCKED or CHANGED.
      cpu->r[5] = 0;
      return;
    }
  }
  // ASSUMPTION: an address in no mapped range reports base 0, size 0, permission NONE (0),
  // state FREE (0) and page flags 0; 3dbrew "Memory Management" gives the FREE value only and
  // not the other fields of an unmapped answer; flips if a saved page or the game reads them
  // when the state is FREE.
  cpu->r[0] = kResultSuccess;
  cpu->r[1] = 0;
  cpu->r[2] = 0;
  cpu->r[3] = kMemoryPermissionNone;
  cpu->r[4] = kMemoryStateFree;
  cpu->r[5] = 0;
}

// svc 0x1F MapMemoryBlock. In: r0 block handle, r1 address, r2 this process's permissions,
// r3 the other process's permissions (3dbrew "SVC" and, for the registers, "Kernel ABI",
// https://www.3dbrew.org/wiki/Kernel_ABI).
// Out: r0 result. Each block says which permission it is mapped with (KObject::c); the memory is
// anonymous, starts as zeros, and is mapped at the address the game names. The block keeps that
// address so that its owner reaches the same memory. Every other shape of request stops.
void svc_map_memory_block(GuestCpu* cpu) {
  constexpr uint32_t kDontCare = 0x10000000;   // MemoryPermission DONTCARE (3dbrew "Memory Management")
  KObject* block = handle_get(cpu->r[0], ObjKind::memory_block);
  const uint32_t addr = cpu->r[1];
  if (block == nullptr) hle_stop("MapMemoryBlock handle 0x%08x", unsigned(cpu->r[0]));
  if (block->b != 0) hle_stop("MapMemoryBlock of a block mapped at 0x%08x", unsigned(block->b));
  if (cpu->r[2] != block->c || cpu->r[3] != kDontCare)
    hle_stop("MapMemoryBlock permissions 0x%x 0x%08x", unsigned(cpu->r[2]), unsigned(cpu->r[3]));
  const uint32_t size = block->a;
  // Never compute addr + size: the range test must not be able to overflow.
  if (addr % 0x1000 != 0 || addr < kSharedBase || addr > kSharedEnd - size ||
      !guest_range_free(addr, size))
    hle_stop("MapMemoryBlock at 0x%08x+0x%08x", unsigned(addr), unsigned(size));
  const int prot = block->c == 3 ? PROT_READ | PROT_WRITE : PROT_READ;   // 3 RW, 1 R
  void* mapped = mmap(reinterpret_cast<void*>(addr), size, prot,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (reinterpret_cast<uint32_t>(mapped) != addr) hle_stop("MapMemoryBlock mmap failed");
  guest_range_add(addr, size, block->c == 3, block->c, kMemoryStateShared);
  block->b = addr;
  cpu->r[0] = kResultSuccess;
}
