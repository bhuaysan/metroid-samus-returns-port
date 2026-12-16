@ Start-up and service-call glue for the C test programs in this directory (t_*.c).
@ _start is the first thing in .text, so it lands on the entry address of the synthetic image.
    .syntax unified
    .arch armv6k
    .arm
    .text
    .globl _start
_start:
    bl    test_main
    svc   0x03                         @ ExitProcess, if test_main returns

@ void svc_call(uint32_t number, struct Regs* io)
@ Loads r0-r5 from io, executes `svc number`, stores r0-r5 back. number must be < 0x40.
@ The number of a service call is part of the instruction, so there is one real `svc N`
@ per number below and this routine jumps to the right one.
    .globl svc_call
    .type svc_call, %function
svc_call:
    push  {r4, r5, r6, r7, lr}
    mov   r6, r1
    adr   r7, svc_table
    add   r7, r7, r0, lsl #3           @ 8 bytes per entry
    ldm   r6, {r0, r1, r2, r3, r4, r5}
    blx   r7
    stm   r6, {r0, r1, r2, r3, r4, r5}
    pop   {r4, r5, r6, r7, pc}
svc_table:
    .set  n, 0
    .rept 0x40
    svc   n
    bx    lr
    .set  n, n + 1
    .endr
