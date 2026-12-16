// Rewrites the three kinds of instruction the game cannot execute as they stand.
//
//   svc N              On this kernel a 32-bit `svc` ignores N and runs the Linux syscall
//                      numbered in r7. So every `svc N` becomes `b stub`; the stub enters
//                      svc_common (entry.s), which calls svc_dispatch().
//   thread register    The game reads its thread block with `mrc p15, 0, Rt, c13, c0, 3`.
//                      In this process that register belongs to libc. So the read becomes
//                      `b<cond> stub`, and the stub loads g_cpu.guest_tls instead.
//   CP15 barriers      `mcr p15, 0, Rt, c7, c10, 4|5` is ARMv6's DSB/DMB. ARMv8 traps and
//                      emulates it. Replaced in place by the ARMv7
//                      encoding, which the CPU executes directly.
//
// Which words are rewritten: the executable segment is scanned word by word, because no
// list of "all code" exists. A pattern is only trusted when enough of its bits are fixed that
// a data word (a float, a pointer, a small integer) cannot plausibly match:
//
//   svc, cond == AL, N < 0x80     25 fixed bits   patched
//   svc, cond != AL, 0 < N < 0x80 21 fixed bits   patched, with the same condition
//   thread-register read          20 fixed bits   patched, any condition
//   barriers                      23 fixed bits   patched, any condition
//   svc, cond != AL, N == 0                       NOT patched. 0x3F000000 is `svclo 0` and
//                                                 the float 0.5; 0xBF000000 is `svclt 0` and
//                                                 -0.5, and the 3DS has no call 0.
//
// A title row may name ranges of the executable segment that hold Thumb code. Thumb uses
// 16-bit opcodes, so a word overlapping such a range is not an A32 instruction: the patcher
// skips it and counts none of it. Without a title row nothing is skipped.
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "guest.h"
#include "title.h"

extern "C" void guest_return_trap();   // entry.s

namespace {
// The first stub, at a fixed address, is where every guest thread's lr points
// (entry.s, RETURN_TRAP). The game keeps that lr on its stacks in the linear heap; the
// loader's own address of guest_return_trap moves with every guest build, this one does not,
// so a recording of the heap no longer depends on the guest's layout.
constexpr uint32_t kReturnTrap = kStubBase;
static_assert(kReturnTrap == 0x01000000, "entry.s's RETURN_TRAP");

bool overlaps_thumb_range(uint32_t at, const ThumbRange* ranges, unsigned count) {
  for (unsigned i = 0; i < count; ++i)
    if (at + 4 > ranges[i].first && at <= ranges[i].last) return true;
  return false;
}

uint32_t* g_stub_next = nullptr;
uint32_t* g_stub_end = nullptr;

// A8.8.18: B<cond> target, from the instruction at `at`.
uint32_t branch(uint32_t cond, uint32_t at, uint32_t target) {
  return (cond << 28) | 0x0A000000u | (((target - (at + 8)) >> 2) & 0x00FFFFFFu);
}

int32_t guest_tls_offset() {
  uint32_t tp;
  __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tp));
  return int32_t(reinterpret_cast<uintptr_t>(&g_cpu.guest_tls) - tp);
}
}  // namespace

bool apply_patches(const Image& image, const Title* title, PatchStats* out, const char** why) {
  const ThumbRange* const thumb_ranges = title != nullptr ? title->thumb_ranges : nullptr;
  const unsigned thumb_range_count = title != nullptr ? title->thumb_range_count : 0;
  if (thumb_range_count != 0 && thumb_ranges == nullptr) {
    *why = "a title row lists Thumb ranges without a list";
    return false;
  }
  void* base = mmap(reinterpret_cast<void*>(kStubBase), kStubSize, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (base != reinterpret_cast<void*>(kStubBase)) { *why = "cannot map the stub area"; return false; }
  g_stub_next = static_cast<uint32_t*>(base);
  g_stub_end = g_stub_next + kStubSize / 4;
  // The return trap (kReturnTrap): A8.8.62 LDR (literal), `ldr pc, [pc, #-4]` loads the next
  // word, guest_return_trap's address, into pc (an ARM address: bit 0 clear, ARM state stays).
  g_stub_next[0] = 0xE51FF004u;
  g_stub_next[1] = uint32_t(reinterpret_cast<uintptr_t>(&guest_return_trap));
  g_stub_next += 2;

  const int32_t tls_off = guest_tls_offset();
  if (tls_off <= -4096 || tls_off >= 4096) { *why = "g_cpu is out of reach of a 12-bit load offset"; return false; }

  PatchStats st;
  uint32_t* const text = reinterpret_cast<uint32_t*>(image.exec_addr);
  const uint32_t words = image.exec_size / 4;
  for (uint32_t i = 0; i < words; ++i) {
    const uint32_t at = image.exec_addr + 4 * i;
    if (overlaps_thumb_range(at, thumb_ranges, thumb_range_count)) continue;   // Thumb code
    const uint32_t w = text[i];
    const uint32_t cond = w >> 28;
    if (g_stub_end - g_stub_next < 8) { *why = "the stub area is full"; return false; }
    const uint32_t stub = uint32_t(reinterpret_cast<uintptr_t>(g_stub_next));

    const bool svc_shape = cond != 0xF && (w & 0x0FFFFF80u) == 0x0F000000u;  // A8.8.228
    if (svc_shape && (cond == 0xE || (w & 0x7Fu) != 0)) {
      g_stub_next[0] = 0xE52DE004u;          // push {lr}
      g_stub_next[1] = 0xE59FE000u;          // ldr  lr, [pc, #0]   -> word 3
      g_stub_next[2] = 0xE12FFF3Eu;          // blx  lr             lr = &word 3
      g_stub_next[3] = uint32_t(reinterpret_cast<uintptr_t>(&svc_common));
      g_stub_next[4] = at + 4;               // where the guest resumes
      g_stub_next[5] = w & 0x7Fu;            // N
      g_stub_next += 6;
      text[i] = branch(cond, at, stub);      // same condition: skipped exactly when the svc was
      ++st.svc;
    } else if (cond != 0xF && (w & 0x0FFF0FFFu) == 0x0E1D0F70u) {  // mrc p15,0,Rt,c13,c0,3
      const uint32_t rt = (w >> 12) & 0xFu;
      if (rt == 15) { *why = "a thread-register read into pc: not a form this patcher handles"; return false; }
      const uint32_t mag = uint32_t(tls_off < 0 ? -tls_off : tls_off);
      g_stub_next[0] = 0xEE1D0F70u | (rt << 12);                              // mrc ... -> libc's pointer
      g_stub_next[1] = (tls_off < 0 ? 0xE5100000u : 0xE5900000u) | (rt << 16) | (rt << 12) | mag;  // ldr Rt,[Rt,#off]
      g_stub_next[2] = branch(0xE, stub + 8, at + 4);
      g_stub_next += 3;
      text[i] = branch(cond, at, stub);      // same condition: skipped exactly when the read was
      ++st.tls;
    } else if (cond != 0xF && (w & 0x0FFF0FDFu) == 0x0E070F9Au) {  // mcr p15,0,Rt,c7,c10,4|5
      // Unconditional replacement even for a conditional original: a barrier has no
      // architectural effect other than ordering, so executing one extra is harmless.
      text[i] = (w & 0x20u) ? 0xF57FF05Fu /* dmb sy */ : 0xF57FF04Fu /* dsb sy */;
      ++st.barrier;
    } else if (svc_shape) {                  // conditional, N == 0: a float constant, left alone
      ++st.cond_svc_like;
    }
  }
  st.stub_bytes = unsigned(reinterpret_cast<uintptr_t>(g_stub_next) - kStubBase);
  if (mprotect(base, kStubSize, PROT_READ | PROT_EXEC) != 0) { *why = "cannot make the stub area executable"; return false; }
  __builtin___clear_cache(reinterpret_cast<char*>(base), reinterpret_cast<char*>(g_stub_next));
  __builtin___clear_cache(reinterpret_cast<char*>(text), reinterpret_cast<char*>(text + words));
  *out = st;
  return true;
}
