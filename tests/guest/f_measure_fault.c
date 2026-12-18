// frames: 4
#include "cfg_test.h"
#include "dma_test.h"

// --measure times the write tracking's fault handler (capture.cpp, on_sigsegv), which runs inside
// the game's own stores. Under --capture (tests/guest/run.sh runs it so, with --measure 1) frame
// 0's RequestDMA compares the heap's first page and protects it; in frame 1 one store of the
// program's into that page faults once. Around that store FPSCR and d0-d15 hold values of this
// program's, and must be the same after it: the handler, with its clock read, leaves them as it
// found them. Without --capture (the f_ loop) the store does not fault and the check holds as
// well.
#define HEAP ((volatile uint8_t*)DT_LINEAR)

static void dma_and_two_idles(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // the idle that raises the VBlank pair
}

// FPSCR = 0x03C0009F (toward zero, flush-to-zero, default NaN, the cumulative exception
// flags), d<n> = {0x5A000000 + n, its complement}; then one byte stored at `p`; returns 1 when
// FPSCR and d0-d15 read back as they were set, 0 otherwise.
#define VSET(n) "mov r2, #0x5A000000\n add r2, r2, #" #n "\n mvn r3, r2\n vmov d" #n ", r2, r3\n"
#define VCMP(n)                                                                       \
  "vmov r2, r3, d" #n "\n mov r1, #0x5A000000\n add r1, r1, #" #n "\n cmp r2, r1\n bne 1f\n" \
  " mvn r1, r1\n cmp r3, r1\n bne 1f\n"
__attribute__((naked, noinline)) static uint32_t store_keeps_vfp(volatile uint8_t* p) {
  __asm__ volatile(
      "push {r4, r5, lr}\n"
      "mov r1, #0x03C00000\n orr r1, r1, #0x9F\n vmsr fpscr, r1\n vmrs r4, fpscr\n"
      VSET(0) VSET(1) VSET(2) VSET(3) VSET(4) VSET(5) VSET(6) VSET(7)
      VSET(8) VSET(9) VSET(10) VSET(11) VSET(12) VSET(13) VSET(14) VSET(15)
      "mov r1, #0xA5\n strb r1, [r0]\n"
      "vmrs r5, fpscr\n cmp r4, r5\n bne 1f\n"
      VCMP(0) VCMP(1) VCMP(2) VCMP(3) VCMP(4) VCMP(5) VCMP(6) VCMP(7)
      VCMP(8) VCMP(9) VCMP(10) VCMP(11) VCMP(12) VCMP(13) VCMP(14) VCMP(15)
      "mov r0, #1\n b 2f\n"
      "1: mov r0, #0\n"
      "2: mov r1, #0\n vmsr fpscr, r1\n pop {r4, r5, pc}\n");
}

void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t i = 0; i < 0x1000; ++i) HEAP[i] = (uint8_t)(i * 5 + 3);
  dma_and_two_idles();                                // frame 0 ends: page 0 compared
  CHECK(store_keeps_vfp(HEAP + 0x40) == 1);           // the store that faults
  CHECK(HEAP[0x40] == 0xA5);
  dma_and_two_idles();                                // frame 1 ends
  dma_and_two_idles();                                // frame 2 ends
  PASS("measure_fault");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
