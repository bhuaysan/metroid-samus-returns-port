// Maps the decoded program where the 3DS maps it. Input is the ELF `romtool elf` writes:
// one PT_LOAD per exheader segment plus a PT_GNU_STACK carrying the main-thread stack size.
#include <elf.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "guest.h"
#include "ranges.h"

namespace {
struct Range { uint32_t addr, len; bool writable; uint32_t permission, state; };
Range g_ranges[kMaxRanges];
unsigned g_range_count = 0;
uint32_t g_commit_total = 0;

struct Segment { uint32_t addr, len; int prot; };
Segment g_segments[8];
unsigned g_segment_count = 0;

uint32_t page_up(uint32_t v) { return (v + kPage - 1) & ~(kPage - 1); }

bool map_fixed(uint32_t addr, uint32_t len, int prot) {
  void* p = mmap(reinterpret_cast<void*>(addr), len, prot,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  return p == reinterpret_cast<void*>(addr);
}
}  // namespace

void guest_range_add(uint32_t addr, uint32_t len, bool writable, uint32_t permission,
                     uint32_t state) {
  // A range that is silently not recorded would make every later pointer into it look
  // invalid, far from the cause. A full table ends the process instead.
  if (g_range_count == sizeof g_ranges / sizeof g_ranges[0]) {
    fprintf(stderr, "guest: STOP the table of mapped guest ranges is full\n");
    exit(3);
  }
  g_ranges[g_range_count++] = {addr, len, writable, permission, state};
}

bool guest_range_free(uint32_t addr, uint32_t len) {
  // A range that runs past 2^32 wraps in 32 bits and would look free: it is not a range of
  // the address space at all, so report it as not free. Compared in 64 bits.
  if (uint64_t(addr) + len > (uint64_t(1) << 32)) return false;
  for (unsigned i = 0; i < g_range_count; ++i) {
    const Range& r = g_ranges[i];
    if (uint64_t(addr) < uint64_t(r.addr) + r.len && r.addr < uint64_t(addr) + len) return false;
  }
  return true;
}

bool guest_range_remove(uint32_t addr, uint32_t len) {
  for (unsigned i = 0; i < g_range_count; ++i) {
    if (g_ranges[i].addr == addr && g_ranges[i].len == len) {
      g_ranges[i] = g_ranges[--g_range_count];
      return true;
    }
  }
  return false;
}

uint32_t guest_commit_total() { return g_commit_total; }
void guest_commit_add(int32_t delta) { g_commit_total += uint32_t(delta); }

uint32_t guest_range_count() { return g_range_count; }

void guest_range_get(uint32_t i, uint32_t* addr, uint32_t* len, bool* writable) {
  *addr = g_ranges[i].addr;
  *len = g_ranges[i].len;
  *writable = g_ranges[i].writable;
}

void guest_range_get_info(uint32_t i, uint32_t* addr, uint32_t* len, uint32_t* permission,
                          uint32_t* state) {
  *addr = g_ranges[i].addr;
  *len = g_ranges[i].len;
  *permission = g_ranges[i].permission;
  *state = g_ranges[i].state;
}

bool guest_range_fresh(uint32_t addr, uint32_t len) {
  return map_fixed(addr, len, PROT_READ | PROT_WRITE);
}

bool guest_range_seal(uint32_t addr, uint32_t len, bool writable) {
  return mprotect(reinterpret_cast<void*>(addr), len, writable ? PROT_READ | PROT_WRITE : PROT_READ) == 0;
}

void guest_range_clear() { g_range_count = 0; }
void guest_commit_set(uint32_t total) { g_commit_total = total; }

bool guest_range_ok(uint32_t addr, uint32_t len) {
  for (unsigned i = 0; i < g_range_count; ++i) {
    const Range& r = g_ranges[i];
    if (addr >= r.addr && len <= r.len && addr - r.addr <= r.len - len) return true;
  }
  return false;
}

bool guest_range_writable(uint32_t addr, uint32_t len) {
  for (unsigned i = 0; i < g_range_count; ++i) {
    const Range& r = g_ranges[i];
    if (r.writable && addr >= r.addr && len <= r.len && addr - r.addr <= r.len - len) return true;
  }
  return false;
}

bool load_image(const char* path, Image* out, const char** why) {
  // 1. Claim the whole 3DS user range before anything else can land in it. NOREPLACE makes
  //    this fail loudly if the loader itself, or the kernel, already put something there.
  void* want = reinterpret_cast<void*>(kGuestBase);
  void* got = mmap(want, kGuestEnd - kGuestBase, PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
  if (got != want) { *why = "the guest address range 0x00100000-0x40000000 is not free"; return false; }

  const int fd = open(path, O_RDONLY);
  if (fd < 0) { *why = "cannot open the image file"; return false; }
  Elf32_Ehdr eh;
  if (pread(fd, &eh, sizeof eh, 0) != ssize_t(sizeof eh) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
      eh.e_ident[EI_CLASS] != ELFCLASS32 || eh.e_machine != EM_ARM || eh.e_type != ET_EXEC ||
      eh.e_phentsize != sizeof(Elf32_Phdr) || eh.e_phnum == 0 || eh.e_phnum > 16) {
    *why = "not an ELF32 ARM executable with a sane program header table";
    close(fd);
    return false;
  }
  Image img;
  img.entry = eh.e_entry;
  for (unsigned i = 0; i < eh.e_phnum; ++i) {
    Elf32_Phdr ph;
    if (pread(fd, &ph, sizeof ph, eh.e_phoff + i * sizeof ph) != ssize_t(sizeof ph)) {
      *why = "short read in the program header table";
      close(fd);
      return false;
    }
    if (ph.p_type == PT_GNU_STACK) { img.stack_size = ph.p_memsz; continue; }
    if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
    const uint32_t len = page_up(ph.p_memsz);
    if (ph.p_vaddr % kPage != 0 || ph.p_vaddr < kGuestBase || ph.p_filesz > ph.p_memsz ||
        len > kStubBase - kGuestBase || ph.p_vaddr > kStubBase - len) {
      *why = "a segment is unaligned or lies outside 0x00100000-0x01000000";
      close(fd);
      return false;
    }
    if (g_segment_count == sizeof g_segments / sizeof g_segments[0]) {
      *why = "more loadable segments than this loader holds";
      close(fd);
      return false;
    }
    // Writable for now: the patcher edits .text. protect_image() applies the real flags.
    if (!map_fixed(ph.p_vaddr, len, PROT_READ | PROT_WRITE) ||
        pread(fd, reinterpret_cast<void*>(ph.p_vaddr), ph.p_filesz, ph.p_offset) != ssize_t(ph.p_filesz)) {
      *why = "cannot map or read a segment";
      close(fd);
      return false;
    }
    const int prot = ((ph.p_flags & PF_R) ? PROT_READ : 0) | ((ph.p_flags & PF_W) ? PROT_WRITE : 0) |
                     ((ph.p_flags & PF_X) ? PROT_EXEC : 0);
    g_segments[g_segment_count++] = {ph.p_vaddr, len, prot};
    // MemoryPermission is the R/W/X bit mask: 1 R, 3 RW, 5 RX, 7 RWX (3dbrew "Memory Management").
    const uint32_t permission = ((ph.p_flags & PF_R) ? kMemoryPermissionR : 0) |
                                ((ph.p_flags & PF_W) ? kMemoryPermissionW : 0) |
                                ((ph.p_flags & PF_X) ? kMemoryPermissionX : 0);
    guest_range_add(ph.p_vaddr, len, (ph.p_flags & PF_W) != 0,   // writable as protect_image leaves it
                    permission, (ph.p_flags & PF_X) ? kMemoryStateCode : kMemoryStatePrivate);
    guest_commit_add(int32_t(len));
    if (ph.p_flags & PF_X) {
      if (img.exec_size != 0) { *why = "more than one executable segment"; close(fd); return false; }
      img.exec_addr = ph.p_vaddr;
      img.exec_size = ph.p_filesz;
    }
    if (ph.p_vaddr + len > img.image_end) img.image_end = ph.p_vaddr + len;
  }
  close(fd);
  if (img.exec_size == 0) { *why = "no executable segment"; return false; }
  if (img.entry < img.exec_addr || img.entry >= img.exec_addr + img.exec_size || (img.entry & 3)) {
    *why = "the entry point is not an ARM address inside the executable segment";
    return false;
  }
  // The stack size is a fact of the program (exheader +0x1C). A missing header is refused,
  // not replaced by a default: a default that happens to fit one game is a hidden assumption.
  if (img.stack_size == 0 || img.stack_size % kPage != 0 || img.stack_size > 0x00100000) {
    *why = "no usable PT_GNU_STACK: the image does not say how large the main thread's stack is";
    return false;
  }
  if (!map_fixed(kStackTop - img.stack_size, img.stack_size, PROT_READ | PROT_WRITE) ||
      !map_fixed(kTlsBase, kTlsArea, PROT_READ | PROT_WRITE) ||
      !map_fixed(kConfigPage, 2 * kPage, PROT_READ | PROT_WRITE)) {  // read-only after hle_init()
    *why = "cannot map the stack, the thread-local page or the system pages";
    return false;
  }
  guest_range_add(kStackTop - img.stack_size, img.stack_size, true, kMemoryPermissionRW,
                  kMemoryStatePrivate);
  guest_commit_add(int32_t(img.stack_size));
  guest_range_add(kTlsBase, kTlsArea, true, kMemoryPermissionRW, kMemoryStatePrivate);
  guest_range_add(kConfigPage, 2 * kPage, false, kMemoryPermissionR,
                  kMemoryStatePrivate);   // read-only once protect_image() has run
  *out = img;
  return true;
}

bool protect_image(const char** why) {
  // The game may read the two system pages and never write them.
  if (mprotect(reinterpret_cast<void*>(kConfigPage), 2 * kPage, PROT_READ) != 0) {
    *why = "cannot make the system pages read-only";
    return false;
  }
  for (unsigned i = 0; i < g_segment_count; ++i) {
    const Segment& s = g_segments[i];
    if (mprotect(reinterpret_cast<void*>(s.addr), s.len, s.prot) != 0) {
      *why = "cannot set a segment's final protection";
      return false;
    }
  }
  return true;
}
