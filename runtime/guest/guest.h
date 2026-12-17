// The guest process: a 32-bit ARM Linux process that maps the decoded 3DS program at the
// addresses the 3DS itself uses and executes it natively.
//
// This header is the contract between the loader, the patcher, the assembly in entry.s and
// the HLE in runtime/hle. entry.s reads GuestCpu by fixed offsets, so its layout is pinned by
// the static_asserts below: change a field and the build stops, it does not misbehave.
#ifndef RUNTIME_GUEST_GUEST_H
#define RUNTIME_GUEST_GUEST_H

#include <stddef.h>
#include <stdint.h>

// --- the 3DS user address space, reproduced one to one --------------------------------
constexpr uint32_t kGuestBase = 0x00100000;   // lowest guest address: where .text starts
constexpr uint32_t kGuestEnd = 0x40000000;    // one past the highest guest address
constexpr uint32_t kStubBase = 0x01000000;    // our stubs. Inside the 3DS code region, so a
constexpr uint32_t kStubSize = 0x00100000;    //   32 MiB ARM branch reaches them from .text
constexpr uint32_t kStackTop = 0x10000000;    // the main thread's stack ends here
constexpr uint32_t kConfigPage = 0x1FF80000;  // configuration memory, read-only to the game
constexpr uint32_t kSharedPage = 0x1FF81000;  // shared page, read-only to the game
constexpr uint32_t kTlsBase = 0x1FF82000;     // thread-local blocks, 0x200 bytes per thread
constexpr uint32_t kTlsSize = 0x200;
constexpr uint32_t kPage = 0x1000;
// Guest threads, the main thread included, one thread-local block each. The area
// at 0x1FF82000 is "Number of threads * 0x1000 / 8" bytes, so it grows with the limit;
// nothing else is mapped above it. A thread reaches its block only through
// GuestCpu::guest_tls.
constexpr uint32_t kMaxThreads = 16;
constexpr uint32_t kTlsArea = kMaxThreads * kTlsSize;
static_assert(kTlsSize == kPage / 8, "0x1000 bytes per 8 threads");
static_assert(kTlsArea % kPage == 0, "the thread-local area is mapped in whole pages");

// --- one guest thread's registers while a service call is being answered -----------------
struct GuestCpu {
  uint32_t r[13];      // 0x00  r0..r12
  uint32_t sp;         // 0x34
  uint32_t lr;         // 0x38
  uint32_t pc;         // 0x3C  where the guest resumes: the word after the svc
  uint32_t cpsr;       // 0x40  only N Z C V Q GE are restored
  uint32_t fpscr;      // 0x44
  uint64_t d[16];      // 0x48  VFPv2 registers d0..d15
  uint32_t host_sp;    // 0xC8  the stack handlers run on (the guest's own is 16 KiB)
  uint32_t guest_tls;  // 0xCC  what the game's `mrc p15, 0, Rt, c13, c0, 3` must read
  uint32_t svc;        // 0xD0  number of the call being answered
  uint32_t svc_site;   // 0xD4  address of the svc instruction, for logs
};
static_assert(offsetof(GuestCpu, sp) == 0x34 && offsetof(GuestCpu, lr) == 0x38);
static_assert(offsetof(GuestCpu, pc) == 0x3C && offsetof(GuestCpu, cpsr) == 0x40);
static_assert(offsetof(GuestCpu, fpscr) == 0x44 && offsetof(GuestCpu, d) == 0x48);
static_assert(offsetof(GuestCpu, host_sp) == 0xC8 && offsetof(GuestCpu, guest_tls) == 0xCC);
static_assert(offsetof(GuestCpu, svc) == 0xD0 && offsetof(GuestCpu, svc_site) == 0xD4);

// One per thread. local-exec: its distance from the thread pointer is a link-time constant,
// which is what lets entry.s and the generated stubs reach it without a call.
extern __thread GuestCpu g_cpu __attribute__((tls_model("local-exec")));

// --- loader.cpp ---------------------------------------------------------------------------
struct Image {
  uint32_t entry = 0;
  uint32_t stack_size = 0;    // from PT_GNU_STACK
  uint32_t exec_addr = 0;     // the executable segment: what the patcher scans
  uint32_t exec_size = 0;
  uint32_t image_end = 0;     // one past the highest mapped image byte
};
// Reserve the guest address space, map the ELF's segments writable, map stack, TLS and the
// two system pages. On failure returns false and *why names the reason.
bool load_image(const char* path, Image* out, const char** why);
// Give every segment its final protection. Call after apply_patches().
bool protect_image(const char** why);
// True when [addr, addr + len) lies inside memory this process has mapped for the guest.
// Every pointer that arrives in a service-call argument goes through this before use.
bool guest_range_ok(uint32_t addr, uint32_t len);
// True when [addr, addr + len) lies inside one range registered writable. A handler that writes
// into a buffer the game names checks this after guest_range_ok() and stops by name when it is
// false: a write into read-only memory (code, the system pages, VRAM, a read-only block) would
// kill the host process instead.
bool guest_range_writable(uint32_t addr, uint32_t len);
// Record a mapped range so guest_range_ok() accepts it; `writable` says whether the game may
// write it once it runs (its final protection: protect_image() sets that of the image and the
// system pages later). `permission` and `state` are what QueryMemory reports for it. Used by
// the loader and by the HLE.
void guest_range_add(uint32_t addr, uint32_t len, bool writable, uint32_t permission,
                     uint32_t state);
// True when no registered range overlaps [addr, addr + len): the space is free to map.
bool guest_range_free(uint32_t addr, uint32_t len);
// Forget a range again (the game freed it). Returns false if no range starts at addr with
// exactly that length: ranges are removed whole, as they were added.
bool guest_range_remove(uint32_t addr, uint32_t len);
// Bytes of memory committed to the game: the image and the main stack at start, then
// whatever ControlMemory adds or frees. The game asks the kernel for this number at
// start-up and sizes its heap from it.
uint32_t guest_commit_total();
void guest_commit_add(int32_t delta);

// --- patch.cpp ----------------------------------------------------------------------------
struct PatchStats {
  unsigned svc = 0;            // `svc N` rewritten to a branch: every unconditional one, and
                               //   every conditional one with N != 0
  unsigned tls = 0;            // thread-register reads, any condition, rewritten
  unsigned barrier = 0;        // CP15 barriers, replaced in place
  unsigned cond_svc_like = 0;  // conditional `svc 0` bit patterns: float constants, NOT patched
  unsigned stub_bytes = 0;
};
struct Title;
// `title` may be null (no title row): then no code range is skipped and every word is
// scanned. The ranges to skip come from title.h.
bool apply_patches(const Image& image, const Title* title, PatchStats* out, const char** why);

// --- trap.cpp -----------------------------------------------------------------------------
// The safety net for a guest svc that was not rewritten. Returns false when the kernel
// refuses the filter (qemu-user does): the caller reports that, it is not fatal on a host.
bool install_svc_net();

// --- entry.s ------------------------------------------------------------------------------
extern "C" {
// Start a guest thread at `entry` with stack pointer `sp` and r0 = `arg` (CreateThread's
// argument; 0 for the main thread). Every other register, the flags and FPSCR start at 0.
[[noreturn]] void guest_enter(uint32_t entry, uint32_t sp, uint32_t arg);
void svc_common();                 // reached only from a generated stub
void svc_dispatch(GuestCpu* cpu);  // runtime/hle/svc.cpp
}

// --- runtime/hle ---------------------------------------------------------------------------
// Called once by main(), after the image is mapped and before the game starts. At this point
// the configuration page and the shared page are still writable; protect_image() makes them
// read-only afterwards. Everything the HLE must set up before the first instruction goes here.
void hle_init();

#endif  // RUNTIME_GUEST_GUEST_H
