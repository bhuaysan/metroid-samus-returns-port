#include "memfill_test.h"

// MemoryFill accepts a buffer in the linear memory and one that ends exactly at the end of
// VRAM: "Addresses ... must be in linear, QTM or VRAM memory" and "The start address ... must
// be below its end address" (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, MemoryFill). VRAM is 0x1F000000-0x1F600000
// (3dbrew "Memory layout", https://www.3dbrew.org/wiki/Memory_layout); the linear buffer is at
// this title's DT_LINEAR (docs/titles/msr.md sections 4 and 8). Completions are PSC0 (id 0) for
// buffer 0 and PSC1 (id 1) for buffer 1, delivered at the idle.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint8_t* mem = (volatile uint8_t*)DT_LINEAR;
  for (uint32_t i = 0; i < 0x2000; ++i) mem[i] = (uint8_t)(i * 7 + 1);

  // A linear buffer in buffer 0: fills [DT_LINEAR, DT_LINEAR + 0x80) and sends PSC0.
  const uint32_t s0 = DT_LINEAR, e0 = DT_LINEAR + 0x80, value0 = 0xCAFEBABEu;
  mf_entry(0, s0, value0, e0, 0, 0, 0, MF_CONTROL, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(t_cmd()[0] == 0x000C0040u && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 1 && GSP_QUEUE[1] == 0);
  uint32_t same = 1;
  for (uint32_t a = s0; a < e0; a += 4) same &= *(volatile uint32_t*)a == value0;
  CHECK(same);
  CHECK(mem[0x080] == (uint8_t)(0x80 * 7 + 1));       // sentinel bytes after the fill
  CHECK(mem[0x083] == (uint8_t)(0x83 * 7 + 1));
  CHECK(VB_QUEUE[1] == 0 && vb_count == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 1 && vb_seen[0] == 0);

  // Buffer 1 in VRAM ending exactly at 0x1F600000, buffer 0 skipped: PSC1 (id 1).
  const uint32_t s1 = 0x1F600000u - 0x40u, e1 = 0x1F600000u, value1 = 0x12345678u;
  mf_entry(1, 0, 0, 0, s1, value1, e1, 0, MF_CONTROL);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 2 && GSP_QUEUE[1] == 0);
  same = 1;
  for (uint32_t a = s1; a < e1; a += 4) same &= *(volatile uint32_t*)a == value1;
  CHECK(same);
  volatile uint8_t* vram = (volatile uint8_t*)DT_VRAM;
  CHECK(vram[s1 - DT_VRAM - 1] == 0);                 // sentinel before the fill
  CHECK(VB_QUEUE[1] == 0 && vb_count == 1);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 2 && vb_seen[1] == 1);
  PASS("gsp_memory_fill_linear");
}
