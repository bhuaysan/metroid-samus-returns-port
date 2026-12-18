// Shared parts of the savestate programs (t_state_* and c_state_ro_heap.c): a line format the
// split runs are compared by, and service calls that check every register a call must leave as
// it found them. Header only; every function is static inline or defined once per program.
#ifndef TESTS_GUEST_STATE_TEST_H
#define TESTS_GUEST_STATE_TEST_H
#include "apt_test.h"
#include "vblank_test.h"

// uint32_t checked_svc_<n>(struct Regs* io, uint32_t seed): r0-r4 from io, the call, r0 and r1
// back into io; returns a mask of what did not survive (bit 4-11 r4-r11, 8-15 d8-d15 by their
// halves, 16 FPSCR). Before the call r5-r11, d8-d15 and FPSCR (a rounding mode 0-3 from the
// seed, flush-to-zero) are set from the seed; a thread parked in the call across a save and a
// load must get them back. Callee-saved registers are saved and restored around it (AAPCS).
#define CHECKED_SVC(n)                                                                    \
  __asm__(".arm\n.globl checked_svc_" #n "\n.type checked_svc_" #n ", %function\n"           \
          "checked_svc_" #n ":\n"                                                         \
          "  push {r4-r11, lr}\n"                                                         \
          "  vpush {d8-d15}\n"                                                            \
          "  push {r0, r1, r2}\n" /* io, seed; 112 bytes in all: sp stays 8-aligned */    \
          SET_D(8) SET_D(9) SET_D(10) SET_D(11) SET_D(12) SET_D(13) SET_D(14) SET_D(15)   \
          "  and r2, r1, #3\n  lsl r2, r2, #22\n  orr r2, r2, #0x01000000\n"              \
          "  vmsr fpscr, r2\n"                                                            \
          "  add r5, r1, #5\n  add r6, r1, #6\n  add r7, r1, #7\n  add r8, r1, #8\n"      \
          "  add r9, r1, #9\n  add r10, r1, #10\n  add r11, r1, #11\n"                    \
          "  mov r12, r0\n"                                                               \
          "  ldr r0, [r12]\n  ldr r1, [r12, #4]\n  ldr r2, [r12, #8]\n"                   \
          "  ldr r3, [r12, #12]\n  ldr r4, [r12, #16]\n"                                  \
          "  svc #" #n "\n"                                                               \
          "  ldr r12, [sp]\n  str r0, [r12]\n  str r1, [r12, #4]\n"                       \
          "  ldr r1, [sp, #4]\n  mov r0, #0\n"                                            \
          "  ldr r2, [r12, #16]\n  cmp r4, r2\n  orrne r0, r0, #0x10\n"                   \
          CMP_R(5, 0x20) CMP_R(6, 0x40) CMP_R(7, 0x80) CMP_R(8, 0x100) CMP_R(9, 0x200)    \
          CMP_R(10, 0x400) CMP_R(11, 0x800)                                               \
          CMP_D(8) CMP_D(9) CMP_D(10) CMP_D(11) CMP_D(12) CMP_D(13) CMP_D(14) CMP_D(15)   \
          "  vmrs r2, fpscr\n  and r3, r1, #3\n  lsl r3, r3, #22\n"                       \
          "  orr r3, r3, #0x01000000\n  cmp r2, r3\n  orrne r0, r0, #0x10000\n"           \
          "  mov r2, #0\n  vmsr fpscr, r2\n"                                              \
          "  add sp, sp, #12\n"                                                           \
          "  vpop {d8-d15}\n"                                                             \
          "  pop {r4-r11, pc}\n")
// dK = (seed + K << 16) : (seed + K << 8), high : low word.
#define SET_D(k) "  add r2, r1, #(" #k " << 8)\n  add r3, r1, #(" #k " << 16)\n  vmov d" #k ", r2, r3\n"
#define CMP_D(k)                                                                         \
  "  vmov r2, r3, d" #k "\n  add r12, r1, #(" #k " << 8)\n  cmp r2, r12\n"                   \
  "  orrne r0, r0, #(1 << " #k ")\n  add r12, r1, #(" #k " << 16)\n  cmp r3, r12\n"          \
  "  orrne r0, r0, #(1 << " #k ")\n"
#define CMP_R(r, bit) "  add r2, r1, #" #r "\n  cmp r" #r ", r2\n  orrne r0, r0, #" #bit "\n"

static inline void st_hex(char* out, uint32_t v) {
  for (int i = 7; i >= 0; --i) {
    out[i] = "0123456789abcdef"[v & 15];
    v >>= 4;
  }
}
static inline uint64_t st_tick(void) {                // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
// "<who> tick=<hi><lo> a=<a> b=<b> c=<c>": the line the halves of a split are compared by. The
// tick is read first, and the line is on this thread's stack: the call may hand the lock over.
static inline void st_report(const char* who, uint32_t a, uint32_t b, uint32_t c) {
  const uint64_t now = st_tick();
  char line[112];
  uint32_t n = 0;
  for (const char* p = who; *p && n < 40; ++p) line[n++] = *p;
  const char* const tags[] = {" tick=", " a=", " b=", " c="};
  const uint32_t v[] = {(uint32_t)(now >> 32), (uint32_t)now, a, b, c};
  for (uint32_t i = 0, k = 0; i < 4; ++i) {
    for (const char* p = tags[i]; *p; ++p) line[n++] = *p;
    if (i == 0) {
      st_hex(line + n, v[k++]);
      n += 8;
    }
    st_hex(line + n, v[k++]);
    n += 8;
  }
  line[n] = 0;
  t_print(line);
}
static inline void st_exit_thread(void) {
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);
}
static inline void st_signal(uint32_t e) {            // SignalEvent
  struct Regs s = {{e, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);
  CHECK(s.r[0] == 0);
}
static inline uint32_t st_create(void (*entry)(uint32_t), uint32_t priority, uint32_t arg,
                                 uint64_t* stack_top) {
  struct Regs c = {{priority, (uint32_t)entry, arg, (uint32_t)stack_top, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread
  CHECK(c.r[0] == 0);
  return c.r[1];
}
// Take every queued interrupt id (as vb_reader does); returns how many VBlank pairs were among
// them (PDC0, id 2, starts a pair).
static inline uint32_t st_drain(void) {
  volatile uint8_t* q = vb_int();
  volatile uint8_t* list = vb_list();
  uint32_t pairs = 0;
  while (q[1] != 0) {
    const uint32_t i = q[0];
    pairs += list[i] == 2;
    q[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
    q[1] = (uint8_t)(q[1] - 1);
  }
  return pairs;
}
#endif  // TESTS_GUEST_STATE_TEST_H
