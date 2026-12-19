// The safety net under patch.cpp. A guest `svc` that was not rewritten must never reach the
// kernel as a Linux system call, because the kernel would run whatever number r7 holds. A
// seccomp filter keyed on the instruction address turns every system call issued from inside
// the guest range into SIGSYS; the handler answers it through the same svc_dispatch() as the
// fast path. This path is for correctness; every site that shows up here is reported once so
// it can be moved to the fast path.
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <ucontext.h>

#include "guest.h"

namespace {
uint8_t g_alt_stack[64 * 1024];   // the handler must not run on the guest's 16 KiB stack
uint32_t g_seen[64];
unsigned g_seen_count = 0;
uint32_t g_inside = 0;   // guest threads inside on_sigsys's call (one runs at a time; atomics anyway)

void on_sigsys(int, siginfo_t*, void* raw) {
  ucontext_t* uc = static_cast<ucontext_t*>(raw);
  mcontext_t& m = uc->uc_mcontext;
  const bool thumb = (m.arm_cpsr & 0x20u) != 0;
  const uint32_t site = uint32_t(m.arm_pc) - (thumb ? 2u : 4u);
  // The service-call number is in the instruction itself (A8.8.228): imm24 in ARM, imm8 in Thumb.
  const uint32_t number = thumb ? (*reinterpret_cast<const uint16_t*>(site) & 0xFFu)
                                : (*reinterpret_cast<const uint32_t*>(site) & 0x00FFFFFFu);
  bool seen = false;
  for (unsigned i = 0; i < g_seen_count; ++i) seen |= g_seen[i] == site;
  if (!seen) {
    if (g_seen_count < sizeof g_seen / sizeof g_seen[0]) g_seen[g_seen_count++] = site;
    fprintf(stderr, "guest: slow path: unpatched %s svc 0x%02x at 0x%08x\n", thumb ? "Thumb" : "ARM",
            unsigned(number), unsigned(site));
  }
  GuestCpu& c = g_cpu;
  const unsigned long* regs = &m.arm_r0;   // arm_r0 .. arm_r10, arm_fp, arm_ip are contiguous
  for (int i = 0; i < 13; ++i) c.r[i] = uint32_t(regs[i]);
  c.sp = uint32_t(m.arm_sp);
  c.lr = uint32_t(m.arm_lr);
  c.pc = uint32_t(m.arm_pc);
  c.cpsr = uint32_t(m.arm_cpsr);
  c.svc = number;
  c.svc_site = site;
  // A thread inside the call (it may wait in it) has its FPSCR and d0-d15 in the signal frame,
  // not in g_cpu: a savestate is refused while one is (svc_net_inside).
  __atomic_add_fetch(&g_inside, 1, __ATOMIC_RELAXED);
  svc_dispatch(&c);
  __atomic_sub_fetch(&g_inside, 1, __ATOMIC_RELAXED);
  unsigned long* out = &m.arm_r0;
  for (int i = 0; i < 13; ++i) out[i] = c.r[i];
  // sp, lr, pc, the flags and the VFP state stay as the kernel saved them: sigreturn
  // restores them, which is exactly "a service call changes only its result registers".
}
}  // namespace

// Savestates: what the net holds once it has answered a call is the sites it reported (stored,
// so that a loaded run does not report them again) and, while a thread is inside a call, that
// thread's FPSCR and d0-d15 in the signal frame (sigreturn restores them; g_cpu does not hold
// them): a save is refused then. Every other part of a call through the net is g_cpu's and the
// HLE's, as on the fast path.
uint32_t svc_net_inside() { return __atomic_load_n(&g_inside, __ATOMIC_RELAXED); }
uint32_t svc_net_sites(uint32_t* out) {
  memcpy(out, g_seen, sizeof g_seen);
  return g_seen_count;
}
void svc_net_sites_set(const uint32_t* sites, uint32_t n) {
  g_seen_count = n;
  memcpy(g_seen, sites, n * sizeof(uint32_t));
}

bool install_svc_net() {
  stack_t ss{};
  ss.ss_sp = g_alt_stack;
  ss.ss_size = sizeof g_alt_stack;
  struct sigaction sa{};
  sa.sa_sigaction = on_sigsys;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
  if (sigaltstack(&ss, nullptr) != 0 || sigaction(SIGSYS, &sa, nullptr) != 0) return false;

  // seccomp_data: nr @0, arch @4, instruction_pointer @8 (low word; the high word is 0 for a
  // 32-bit task). Trap when kGuestBase <= ip < kGuestEnd, allow everything else - which
  // includes this loader, linked far above the guest range.
  static struct sock_filter prog[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, instruction_pointer)),
      BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, kGuestBase, 0, 2),
      BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, kGuestEnd, 1, 0),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  };
  static struct sock_fprog fprog = {sizeof prog / sizeof prog[0], prog};
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
  return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &fprog) == 0;
}
