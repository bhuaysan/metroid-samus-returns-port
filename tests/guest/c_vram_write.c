// expect-stop: (guest code), address 0x1f000400, lr 0x
// expect-pc-in: test_main
#include "guest_test.h"

// The game may read VRAM and never write it: runtime/hle/ipc_gsp.cpp maps VRAM read-only
// (gsp_vram_map). A write must kill the process (SIGSEGV), as on a console; tests/guest/run.sh
// wants exit 139, the data abort line (svc.cpp on_fatal), "debug: VRAM read" and no PASS.
void test_main(void) {
  volatile uint32_t* vram = (volatile uint32_t*)0x1F000000u;
  CHECK(vram[0] == 0 && vram[0x17FFFF] == 0);         // the first and the last word read
  t_print("VRAM read");
  vram[0x100] = 1;
  PASS("c_vram_write");   // reaching this line is the failure
}
