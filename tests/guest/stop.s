@ The smallest program that reaches a service call with no handler: the loader must stop,
@ name the call, and exit 3 - never invent a return value. 0x04 GetProcessAffinityMask is used
@ because it is still a TODO entry; when it gains a handler, pick another TODO.
    .syntax unified
    .arch armv6k
    .arm
    .text
    .globl _start
_start:
    svc   0x04
    svc   0x03
