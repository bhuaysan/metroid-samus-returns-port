@ The places where control crosses between the game's code and ours.
@
@ GuestCpu offsets are pinned by static_asserts in guest.h; the .equ lines below must match.
@ All of this is ARM state. The game is ARMv6K; this file may use ARMv7 because it only ever
@ runs on the device's own CPU or under qemu-arm's default CPU.
    .syntax unified
    .arch armv7-a
    .fpu vfpv3-d16
    .arm
    .text

    .equ CPU_R12,     0x30
    .equ CPU_SP,      0x34
    .equ CPU_LR,      0x38
    .equ CPU_PC,      0x3C
    .equ CPU_CPSR,    0x40
    .equ CPU_FPSCR,   0x44
    .equ CPU_D,       0x48
    .equ CPU_HOST_SP, 0xC8
    .equ CPU_SVC,     0xD0
    .equ CPU_SITE,    0xD4
@ Where a guest thread's lr points: the first stub of the stub area at kStubBase
@ (guest.h), which patch.cpp fills with a jump to guest_return_trap. The game pushes lr onto its
@ stacks in the linear heap, so this word must not depend on where the loader's own text lies;
@ patch.cpp's static_assert keeps the two in step.
    .equ RETURN_TRAP, 0x01000000

@ [[noreturn]] void guest_enter(uint32_t entry, uint32_t sp, uint32_t arg)
@ Start a guest thread: r0 = arg (CreateThread: "r0 will be initialized to the given arg"),
@ sp = sp, lr = RETURN_TRAP (which reaches guest_return_trap), every other core register 0
@ (d0-d15 keep the host's values; only FPSCR is cleared). The
@ stack we were called on becomes the stack every service-call handler of this thread runs
@ on; the guest never sees it. The entry address stays in the word at host_sp, for the
@ trap. The reference gives a new thread only sp and r0, so what a return from the entry
@ function reaches on a 3DS is unknown: the trap stops the process by name instead.
    .globl guest_enter
    .type guest_enter, %function
guest_enter:
    mrc   p15, 0, r12, c13, c0, 3      @ this thread's pointer, as libc set it
    ldr   r3, .Lcpu_off_enter
    add   r12, r12, r3                 @ &g_cpu
    push  {r0, r1}                     @ the entry, for guest_return_trap; sp stays 8-aligned
    str   sp, [r12, #CPU_HOST_SP]
    str   r0, [r1, #-4]                @ the entry, just below the guest's stack top
    mov   lr, #RETURN_TRAP             @ where a return from the entry function lands
    mov   sp, r1
    mov   r0, r2                       @ the thread's argument
    mov   r1, #0
    mov   r2, #0
    mov   r3, #0
    mov   r4, #0
    mov   r5, #0
    mov   r6, #0
    mov   r7, #0
    mov   r8, #0
    mov   r9, #0
    mov   r10, #0
    mov   r11, #0
    mov   r12, #0
    msr   APSR_nzcvqg, r1
    vmsr  fpscr, r1
    ldr   pc, [sp, #-4]                @ to the entry; interworking, as bx would be
.Lcpu_off_enter:
    .word g_cpu(TPOFF)
    .size guest_enter, . - guest_enter

@ guest_return_trap: reached only when a guest thread returns from its entry function (through
@ the stub at RETURN_TRAP). Back
@ onto the thread's host stack, then guest_thread_returned(entry) (runtime/hle/svc.cpp),
@ which stops the process and does not return.
    .globl guest_return_trap
    .type guest_return_trap, %function
guest_return_trap:
    mrc   p15, 0, r12, c13, c0, 3
    ldr   r0, .Lcpu_off_trap
    add   r12, r12, r0                 @ &g_cpu
    ldr   sp, [r12, #CPU_HOST_SP]
    ldr   r0, [sp]                     @ the entry guest_enter kept there
    bl    guest_thread_returned
.Lcpu_off_trap:
    .word g_cpu(TPOFF)
    .size guest_return_trap, . - guest_return_trap

@ svc_common: reached from a stub that patch.cpp generated for one `svc N` site.
@   on entry: lr -> { &svc_common, site + 4, N }     (the stub's literal table)
@             [sp] = the guest's lr                  (the stub pushed it)
@             every other register is the guest's
@ It saves the whole guest state into g_cpu, runs svc_dispatch() on the host stack, restores
@ the state the handler left in g_cpu and continues the guest at g_cpu.pc.
@ A real svc changes only its documented result registers, so everything else must come back
@ bit for bit: r0-r12, sp, lr, the flags, FPSCR and d0-d15.
    .globl svc_common
    .type svc_common, %function
svc_common:
    push  {r12, lr}                    @ free two registers; 12 guest stack bytes in use now
    mrc   p15, 0, r12, c13, c0, 3
    ldr   lr, .Lcpu_off_svc
    add   r12, r12, lr                 @ r12 = &g_cpu
    stmia r12, {r0-r11}
    pop   {r0, r1}                     @ r0 = guest r12, r1 = the stub's literal table
    str   r0, [r12, #CPU_R12]
    pop   {r2}                         @ guest lr; sp is now the guest's own again
    str   sp, [r12, #CPU_SP]
    str   r2, [r12, #CPU_LR]
    ldr   r2, [r1, #4]
    str   r2, [r12, #CPU_PC]           @ resume at site + 4
    sub   r2, r2, #4
    str   r2, [r12, #CPU_SITE]
    ldr   r2, [r1, #8]
    str   r2, [r12, #CPU_SVC]
    mrs   r2, apsr
    str   r2, [r12, #CPU_CPSR]
    vmrs  r2, fpscr
    str   r2, [r12, #CPU_FPSCR]
    add   r2, r12, #CPU_D
    vstmia r2, {d0-d15}
    ldr   sp, [r12, #CPU_HOST_SP]      @ handlers get a real stack, not the guest's 16 KiB
    mov   r4, r12                      @ callee-saved: survives the call
    mov   r0, r12
    bl    svc_dispatch

@ The restore tail, also reached from guest_resume with r4 = &g_cpu: everything comes from g_cpu.
.Lsvc_restore:
    add   r2, r4, #CPU_D
    vldmia r2, {d0-d15}
    ldr   r2, [r4, #CPU_FPSCR]
    vmsr  fpscr, r2
    ldr   r2, [r4, #CPU_CPSR]
    msr   APSR_nzcvqg, r2
    ldr   sp, [r4, #CPU_SP]
    ldr   r2, [r4, #CPU_PC]
    push  {r2}                         @ the resume address, popped into pc last
    mov   r12, r4
    ldr   lr, [r12, #CPU_LR]
    ldmia r12, {r0-r11}
    ldr   r12, [r12, #CPU_R12]
    pop   {pc}
.Lcpu_off_svc:
    .word g_cpu(TPOFF)
    .size svc_common, . - svc_common

@ [[noreturn]] void guest_resume(uint32_t entry)
@ Continue a guest thread inside the service call it was parked in, on a new host thread of a
@ process that loaded a savestate: g_cpu holds the registers its call returns with - those
@ svc_common saved, with the results the waker wrote (runtime/hle/threads.cpp) - so it goes on
@ exactly as svc_common does after svc_dispatch returns. The stack we were called on becomes the
@ thread's host stack for its later calls, as guest_enter's does, and the word at host_sp holds
@ its entry for guest_return_trap.
    .globl guest_resume
    .type guest_resume, %function
guest_resume:
    mrc   p15, 0, r12, c13, c0, 3
    ldr   r3, .Lcpu_off_resume
    add   r4, r12, r3                  @ r4 = &g_cpu, as svc_common's restore tail wants it
    push  {r0, r1}                     @ the entry, for guest_return_trap; sp stays 8-aligned
    str   sp, [r4, #CPU_HOST_SP]
    b     .Lsvc_restore
.Lcpu_off_resume:
    .word g_cpu(TPOFF)
    .size guest_resume, . - guest_resume
