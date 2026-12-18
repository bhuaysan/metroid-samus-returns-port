#include "gsp_test.h"

// SaveVramSysArea with the rights answers result 0. ImportDisplayCaptureInfo answers, per
// screen, left VA, right VA (top only; 0 for the bottom), format and stride of the framebuffer
// info entry at the header's index (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Framebuffer Info: top at +0x200, bottom at
// +0x240, entries of 7 words after the 4-byte header; 3dbrew "GSPGPU:ImportDisplayCaptureInfo",
// https://www.3dbrew.org/wiki/GSPGPU:ImportDisplayCaptureInfo for the order).
static void entry(uint32_t base, uint32_t index, uint32_t left, uint32_t right, uint32_t stride,
                  uint32_t format) {
  volatile uint8_t* header = (volatile uint8_t*)(0x10000000u + base);
  volatile uint32_t* e = (volatile uint32_t*)(0x10000000u + base + 4 + 0x1C * index);
  header[0] = (uint8_t)index;
  header[1] = 1;
  e[0] = index; e[1] = left; e[2] = right; e[3] = stride; e[4] = format; e[5] = 0; e[6] = 0;
}

void test_main(void) {
  const uint32_t gsp = gsp_mapped(1);
  uint32_t* cmd = t_cmd();
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  cmd[0] = 0x00190000u;                               // SaveVramSysArea
  svc_call(0x32, &q);
  CHECK(q.r[0] == 0 && cmd[0] == 0x00190040u && cmd[1] == 0);

  entry(0x200, 0, 0x30000000u, 0x30100000u, 0x2D0, 0x41);   // top, entry 0 (not chosen)
  entry(0x200, 1, 0x30200000u, 0x30300000u, 0x2D0, 0x42);   // top, entry 1: the index
  entry(0x240, 0, 0x30400000u, 0x30500000u, 0x1E0, 0x03);   // bottom, entry 0: the index
  cmd[0] = 0x00180000u;                               // ImportDisplayCaptureInfo
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0 && cmd[0] == 0x00180240u && cmd[1] == 0);
  CHECK(cmd[2] == 0x30200000u && cmd[3] == 0x30300000u && cmd[4] == 0x42 && cmd[5] == 0x2D0);
  CHECK(cmd[6] == 0x30400000u && cmd[7] == 0 && cmd[8] == 0x03 && cmd[9] == 0x1E0);
  PASS("gsp_home");
}
