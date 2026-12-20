#include "gsp_test.h"

// gsp::Gpu WriteHWRegs and WriteHWRegsWithMask (3dbrew "GSPGPU:WriteHWRegs",
// "GSPGPU:WriteHWRegsWithMask"): with the rendering rights, writes to the registers ipc_gsp.cpp
// accepts answer header 0x00010040 / 0x00020040 and result 0: a whole 0x80-byte block of the top
// screen's framebuffer setup, the last word of the bottom one, a GPU init word, and a Memory
// Fill control word whose bit 0 stays clear (mask 0xFF with data 0, and data 1 with mask 0).
static uint32_t words[32], masks[32];

static void ok(uint32_t gsp, uint32_t offset, uint32_t size, int masked) {
  CHECK(gsp_hwregs(gsp, offset, size, words, masked ? masks : 0, GSP_DESC0(size),
                   GSP_DESC1(size)) == 0);
  CHECK(t_cmd()[0] == (masked ? 0x00020040u : 0x00010040u) && t_cmd()[1] == 0);
}

void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  for (int i = 0; i < 32; ++i) words[i] = 0x5A000000u + i;
  ok(gsp, 0x400400u, 0x80, 0);       // top framebuffer setup, 32 words
  ok(gsp, 0x4005FCu, 4, 0);          // the last word of the bottom one
  ok(gsp, 0x401080u, 4, 0);          // a GPU init word
  words[0] = 0; masks[0] = 0xFF;
  ok(gsp, 0x40001Cu, 4, 1);          // Memory Fill 1 control: bits 0-7 cleared
  words[0] = 1; masks[0] = 0;
  ok(gsp, 0x40002Cu, 4, 1);          // Memory Fill 2 control: bit 0 of the data masked off
  PASS("gsp_hwregs");
}
