@ A synthetic "game" for the guest loader: hand-written ARMv6K, nothing ROM-derived.
@ It contains one of every instruction kind runtime/guest/patch.cpp rewrites, checks that
@ each behaves as the original would have, and reports through two real 3DS service calls:
@ OutputDebugString (0x3D) and ExitProcess (0x03).
@
@ Expected patch counts are fixed by this file and asserted in tests/guest/run.sh:
@   svc 7   (five unconditional: the preservation check, the wrapper, three ExitProcess
@            or report sites; and two conditional, one skipped and one taken)
@   tls 3   (unconditional, conditional-not-taken, conditional-taken)
@   barrier 2
@   cond_svc_like 1   (the 0.5f literal: it must NOT be rewritten)
    .syntax unified
    .arch armv6k
    .fpu vfpv2
    .arm
    .text
    .globl _start
_start:
    @ 1. thread register, unconditional: must read the first thread-local block
    mrc   p15, 0, r4, c13, c0, 3
    ldr   r5, =0x1FF82000
    mov   r10, #1
    cmp   r4, r5
    bne   fail
    @ 2. thread register, condition false: the destination must keep its value
    mov   r10, #2
    mov   r6, #0x55
    cmp   r6, #0                       @ Z clear
    mrceq p15, 0, r6, c13, c0, 3
    cmp   r6, #0x55
    bne   fail
    @ 3. thread register, condition true
    mov   r10, #3
    cmp   r6, #0x55                    @ Z set
    mrceq p15, 0, r7, c13, c0, 3
    cmp   r7, r5
    bne   fail
    @ 4. the thread-local block is writable memory
    mov   r10, #4
    ldr   r0, =0xC0FFEE00
    str   r0, [r4, #0x80]
    ldr   r1, [r4, #0x80]
    cmp   r0, r1
    bne   fail
    @ 5. CP15 barriers execute and change nothing
    mov   r10, #5
    mov   r0, #0
    mcr   p15, 0, r0, c7, c10, 4
    mcr   p15, 0, r0, c7, c10, 5
    @ 6. a literal that looks like a conditional svc (0x3F000000 = 0.5f = `svclo 0`) is data
    mov   r10, #6
    ldr   r0, half
    ldr   r1, =0x3F000000
    cmp   r0, r1
    bne   fail
    @ 7. a service call changes nothing but its results: OutputDebugString has none, so
    @    every register, the flags, sp, lr, FPSCR and a VFP register must come back intact
    mov   r10, #7
    mov   r0, #0x03000000              @ FZ | DN, what the real game sets
    vmsr  fpscr, r0
    vldr  d8, dconst
    vldr  s0, half
    adr   r0, msg_mid
    mov   r1, #10                        @ length of msg_mid
    ldr   r2, =0x22222222
    ldr   r3, =0x33333333
    ldr   r4, =0x44444444
    ldr   r5, =0x55555555
    ldr   r6, =0x66666666
    ldr   r7, =0x77777777
    ldr   r8, =0x88888888
    ldr   r9, =0x99999999
    ldr   r11, =0xBBBBBBBB
    ldr   r12, =0xCCCCCCCC
    ldr   lr, =0xEEEEEEE0
    mov   r10, sp                      @ r10 holds sp across the call
    cmn   r2, r2                       @ N=0 Z=0 C=0 V=1 ... a non-trivial flag pattern
    mrs   r1, cpsr
    str   r1, [sp, #-4]                @ below sp: the stub's transient pushes must not need more than 12 bytes
    mov   r1, #10                        @ length of msg_mid
    cmn   r2, r2
    svc   0x3D
    mrs   r1, cpsr                     @ flags after
    str   r1, [sp, #-8]
    cmp   r10, sp
    mov   r10, #7
    bne   fail
    adr   r1, msg_mid
    cmp   r0, r1
    bne   fail
    ldr   r1, =0x22222222
    cmp   r2, r1
    ldreq r1, =0x33333333
    cmpeq r3, r1
    ldreq r1, =0x44444444
    cmpeq r4, r1
    ldreq r1, =0x55555555
    cmpeq r5, r1
    ldreq r1, =0x66666666
    cmpeq r6, r1
    ldreq r1, =0x77777777
    cmpeq r7, r1
    ldreq r1, =0x88888888
    cmpeq r8, r1
    ldreq r1, =0x99999999
    cmpeq r9, r1
    ldreq r1, =0xBBBBBBBB
    cmpeq r11, r1
    ldreq r1, =0xCCCCCCCC
    cmpeq r12, r1
    ldreq r1, =0xEEEEEEE0
    cmpeq lr, r1
    bne   fail
    mov   r10, #8                      @ the flags
    cmn   r2, r2
    mrs   r0, cpsr
    ldr   r1, [sp, #-8]
    eor   r0, r0, r1
    tst   r0, #0xF0000000
    bne   fail
    mov   r10, #9                      @ FPSCR and VFP registers
    vmrs  r0, fpscr
    cmp   r0, #0x03000000
    bne   fail
    vmov  r0, r1, d8
    ldr   r2, dconst
    ldr   r3, dconst + 4
    cmp   r0, r2
    cmpeq r1, r3
    bne   fail
    vmov  r0, s0
    ldr   r1, half
    cmp   r0, r1
    bne   fail
    @ 10. a conditional service call is rewritten too: skipped when its condition is false
    @     (it must print nothing), made when it is true (it prints once)
    adr   r0, msg_cond
    mov   r1, #11                      @ length of msg_cond
    cmp   r1, #0                       @ NE
    svceq 0x3D
    svcne 0x3D
    @ all good
    adr   r0, msg_ok
    mov   r1, #9                         @ length of msg_ok
    bl    report
    svc   0x03
fail:                                  @ r10 = the number of the check that failed
    add   r10, r10, #'0'
    adr   r0, msg_fail
    strb  r10, [sp, #-16]
    mov   r1, #20                        @ length of msg_fail
    bl    report
    sub   r0, sp, #16
    mov   r1, #1
    svc   0x3D
    svc   0x03
report:                                @ a wrapper shaped like the SDK's: svc N; bx lr
    svc   0x3D
    bx    lr
    .balign 4
half:      .float 0.5
    .balign 8
dconst:    .double 123456.789
msg_mid:   .ascii "smoke: mid"
msg_cond:  .ascii "smoke: cond"
msg_ok:    .ascii "smoke: ok"
msg_fail:  .ascii "smoke: FAIL at check"
    .balign 4
    .ltorg
