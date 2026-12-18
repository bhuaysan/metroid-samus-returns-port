// expect-stop: TriggerCmdReqQueue GX command 0x00010002
#include "memfill_test.h"
// MemoryFill with the command header's stop-processing bit set (byte 2 bit 0, 3dbrew "GSP
// Shared Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, GX Command Queue): not run.
void test_main(void) {
  dt_setup(1);
  mf_entry(0, DT_VRAM, 0x12345678u, DT_VRAM + 0x40, 0, 0, 0, MF_CONTROL, 0);
  GSP_ENTRY(0)[0] = 0x00010002u;
  GSP_QUEUE[1] = 1;
  gsp_trigger(dt_gsp);
  PASS("s_gsp_gx_command");   // reaching this line is the failure
}
