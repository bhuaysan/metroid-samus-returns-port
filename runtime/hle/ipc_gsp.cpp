// The graphics service gsp::Gpu is not imported yet. Its process memory layout is already part
// of this module contract (ipc.h): VRAM lies at 0x1F000000, 0x600000 bytes, read-only to the
// game (3dbrew "Memory layout", https://www.3dbrew.org/wiki/Memory_layout, ARM11 User-land
// memory regions). Only the mapping is here until the GSP ticket brings the service.
#include <sys/mman.h>

#include "../guest/guest.h"
#include "ipc.h"
#include "svc_handlers.h"

void gsp_vram_map() {
  if (!guest_range_free(kVram, kVramSize)) hle_stop("VRAM is mapped already");
  void* mapped = mmap(reinterpret_cast<void*>(kVram), kVramSize, PROT_READ,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (reinterpret_cast<uint32_t>(mapped) != kVram) hle_stop("VRAM mmap failed");
  guest_range_add(kVram, kVramSize, false);
}
