// The graphics service gsp::Gpu is not imported yet. Its process memory layout is already part
// of this module contract (ipc.h): VRAM lies at 0x1F000000, 0x600000 bytes (3dbrew "Memory
// layout", https://www.3dbrew.org/wiki/Memory_layout, ARM11 User-land memory regions: "VRAM,
// access to this is specified by the exheader"). Only the mapping is here until the GSP ticket
// brings the service.
#include <sys/mman.h>

#include "../guest/guest.h"
#include "../guest/ranges.h"
#include "ipc.h"
#include "svc_handlers.h"

// ASSUMPTION: this title's ExHeader maps VRAM read-only for the game, so the mapping uses
// PROT_READ and its range is non-writable; no ExHeader dump is available in this tree to
// measure its memory descriptor; flips if the ExHeader grants write access to VRAM.
void gsp_vram_map() {
  if (!guest_range_free(kVram, kVramSize)) hle_stop("VRAM is mapped already");
  void* mapped = mmap(reinterpret_cast<void*>(kVram), kVramSize, PROT_READ,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (reinterpret_cast<uint32_t>(mapped) != kVram) hle_stop("VRAM mmap failed");
  guest_range_add(kVram, kVramSize, false, kMemoryPermissionR, kMemoryStatePrivate);
}
