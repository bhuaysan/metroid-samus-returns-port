@ Proves that apply_patches never touches instruction-shaped words inside the two Thumb-code
@ ranges the test supplies through GUEST_TEST_THUMB_RANGES, nor counts them in PatchStats,
@ while the normal ARM rewrite kinds outside the ranges are still rewritten and counted.
@
@ .text spans from 0x00100000 to 0x00308ce0, one executable segment:
@   - four blocks of the rewritten word shapes sit inside the two Thumb ranges (each at the
@     start and at the last word overlapping the inclusive end of its range);
@   - the ARM code and its data sit at 0x00110000, between the two ranges.
@ Expected normal patch counts, asserted by tests/guest/run.sh:
@   svc 2 (OutputDebugString and ExitProcess), tls 1, barrier 1, cond_svc_like 1.
@ The second run without ranges rewrites and counts all four blocks too:
@   svc 10, tls 5, barrier 9, cond_svc_like 9.
    .syntax unified
    .arch armv6k
    .arm
    .text

.macro word_shapes
    .word 0xEF00003D  @ svc 0x3D (AL)
    .word 0x1F00003D  @ svcne 0x3D (conditional, N != 0)
    .word 0xEE1D4F70  @ mrc p15, 0, r4, c13, c0, 3 (thread register)
    .word 0xEE070F9A  @ mcr p15, 0, r0, c7, c10, 4 (CP15 barrier)
    .word 0xEE070FBA  @ mcr p15, 0, r0, c7, c10, 5 (CP15 barrier)
    .word 0x3F000000  @ svclo 0 / 0.5f (conditional-svc-like)
    .word 0xBF000000  @ svclt 0 / -0.5f (conditional-svc-like)
.endm

    @ Range 1 start: 0x00100048.
    .org 0x48
    word_shapes
    @ Range 1 end: 0x00108d42; the last word at 0x00108d40 overlaps it.
    .org 0x8d28
    word_shapes

    @ ARM code between the ranges, at 0x00110000.
    .org 0x10000
    .globl _start
_start:
    @ Expected values of the seven shapes, built from inverted literals so no literal in
    @ the code region is itself an instruction-shaped word.
    ldr   r4, inv_svc
    mvn   r4, r4
    ldr   r5, inv_svc_cond
    mvn   r5, r5
    ldr   r6, inv_tls
    mvn   r6, r6
    ldr   r7, inv_barrier4
    mvn   r7, r7
    ldr   r8, inv_barrier5
    mvn   r8, r8
    ldr   r9, inv_cond_svc_a
    mvn   r9, r9
    ldr   r10, inv_cond_svc_b
    mvn   r10, r10
    adr   r11, block_addrs
    mov   r12, #4
check_block:
    ldr   r0, [r11], #4
    ldr   r1, [r0, #0]
    cmp   r1, r4
    bne   fail
    ldr   r1, [r0, #4]
    cmp   r1, r5
    bne   fail
    ldr   r1, [r0, #8]
    cmp   r1, r6
    bne   fail
    ldr   r1, [r0, #12]
    cmp   r1, r7
    bne   fail
    ldr   r1, [r0, #16]
    cmp   r1, r8
    bne   fail
    ldr   r1, [r0, #20]
    cmp   r1, r9
    bne   fail
    ldr   r1, [r0, #24]
    cmp   r1, r10
    bne   fail
    subs  r12, r12, #1
    bne   check_block

    @ Normal thread-register read outside the ranges.
    mrc   p15, 0, r1, c13, c0, 3
    ldr   r2, =0x1FF82000
    cmp   r1, r2
    bne   fail
    @ Normal CP15 barrier outside the ranges.
    mov   r0, #0
    mcr   p15, 0, r0, c7, c10, 4
    @ Normal conditional-svc-like literal outside the ranges: counted, left as 0.5f.
    ldr   r0, half
    mov   r1, #0x3F000000
    cmp   r0, r1
    bne   fail

    adr   r0, msg_ok
    mov   r1, #17                    @ length of "PASS thumb_ranges"
    b     report
fail:
    adr   r0, msg_fail
    mov   r1, #17                    @ length of "FAIL thumb_ranges"
report:
    svc   0x3D
    mov   r0, #0
    svc   0x03

    .balign 4
block_addrs:
    .word 0x00100048  @ range 1 start
    .word 0x00108d28  @ range 1 end words
    .word 0x002fcee8  @ range 2 start
    .word 0x00308cc4  @ range 2 end words
inv_svc:       .word 0x10FFFFC2  @ ~0xEF00003D
inv_svc_cond:  .word 0xE0FFFFC2  @ ~0x1F00003D
inv_tls:       .word 0x11E2B08F  @ ~0xEE1D4F70
inv_barrier4:  .word 0x11F8F065  @ ~0xEE070F9A
inv_barrier5:  .word 0x11F8F045  @ ~0xEE070FBA
inv_cond_svc_a: .word 0xC0FFFFFF @ ~0x3F000000
inv_cond_svc_b: .word 0x40FFFFFF @ ~0xBF000000
half:          .word 0x3F000000  @ normal conditional-svc-like literal, not patched
msg_ok:        .ascii "PASS thumb_ranges"
msg_fail:      .ascii "FAIL thumb_ranges"
    .balign 4
    .ltorg

    @ Range 2 start: 0x002fcee8.
    .org 0x1fcee8
    word_shapes
    @ Range 2 end: 0x00308cde; the last word at 0x00308cdc overlaps it.
    .org 0x208cc4
    word_shapes
