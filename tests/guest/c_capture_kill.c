#include "dma_test.h"

// --capture flushes both files at the end of every frame (capture.cpp frame_end), so a run that
// is killed leaves whole frames. This program ends by a write the host kills (SIGSEGV, no exit
// handler runs, so nothing is flushed at the end), after three frames: tests/guest/run.sh passes
// it --capture and then asks tests/capture-heap-check.py killed to read what is on disk: frames
// 0-2 at least, indexed and complete. Without --capture it is an ordinary c_ program (exit 139,
// "debug: VRAM read").
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* mem = (volatile uint32_t*)DT_LINEAR;
  mem[0] = 0x12345678u;
  dma_one(DT_LINEAR, DT_VRAM, 4, 1);                  // frame 0 holds a memory record and a GX
  CHECK(vb_wait(vb_done) == 0);                       // the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // pair 1: frame 0 is written
  CHECK(vb_wait(vb_done) == 0);                       // pair 2: frame 1
  CHECK(vb_wait(vb_done) == 0);                       // pair 3: frame 2
  t_print("VRAM read");
  ((volatile uint32_t*)DT_VRAM)[0x100] = 1;           // the host kills the process here
  PASS("c_capture_kill");   // reaching this line is the failure
}
