#include "memfill_test.h"

// GX command 2, MemoryFill: words 1-3 buffer 0 start/value/end, words 4-6 buffer 1
// start/value/end, word 7 control0 | (control1 << 16) (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, MemoryFill). A start of 0 skips its buffer
// (end, value and control included); an active buffer's 32-bit value fills [start, end) in
// little-endian order. Its completion queues PSC0 (id 0) for buffer 0, PSC1 (id 1) for buffer 1
// alone, and only PSC0 when both are active ("GSP will only dispatch PSC0"), through
// gsp_complete at the idle when no guest thread can run (Interrupt Queue on the same page).
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint8_t* vram = (volatile uint8_t*)DT_VRAM;

  // One VRAM buffer in buffer 0, with a non-zero value and the 0x0201 control.
  const uint32_t s0 = DT_VRAM + 0x1000, e0 = DT_VRAM + 0x1040, value0 = 0xA1B2C3D4u;
  mf_entry(0, s0, value0, e0, 0, 0, 0, MF_CONTROL, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(t_cmd()[0] == 0x000C0040u && t_cmd()[1] == 0);   // header, result
  CHECK(GSP_QUEUE[0] == 1 && GSP_QUEUE[1] == 0);      // the GX queue is empty
  uint32_t same = 1;
  for (uint32_t a = s0; a < e0; a += 4) same &= *(volatile uint32_t*)a == value0;
  CHECK(same);
  CHECK(vram[s0 - DT_VRAM - 1] == 0 && vram[s0 - DT_VRAM - 4] == 0);   // sentinels around it
  CHECK(vram[e0 - DT_VRAM] == 0 && vram[e0 - DT_VRAM + 3] == 0);
  CHECK(VB_QUEUE[1] == 0 && vb_count == 0);           // PSC0 waits until no thread can run
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 1 && vb_seen[0] == 0);            // PSC0, and no VBlank with it

  // Both buffers at once, different values and lengths: only one PSC0, no PSC1.
  const uint32_t s00 = DT_VRAM + 0x2000, e00 = DT_VRAM + 0x2040, value00 = 0x11223344u;
  const uint32_t s10 = DT_VRAM + 0x3000, e10 = DT_VRAM + 0x3080, value10 = 0x55667788u;
  mf_entry(1, s00, value00, e00, s10, value10, e10, MF_CONTROL, MF_CONTROL);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 2 && GSP_QUEUE[1] == 0);
  same = 1;
  for (uint32_t a = s00; a < e00; a += 4) same &= *(volatile uint32_t*)a == value00;
  for (uint32_t a = s10; a < e10; a += 4) same &= *(volatile uint32_t*)a == value10;
  CHECK(same);
  CHECK(vram[s00 - DT_VRAM - 1] == 0 && vram[e00 - DT_VRAM] == 0 &&
        vram[s10 - DT_VRAM - 1] == 0 && vram[e10 - DT_VRAM] == 0);
  CHECK(VB_QUEUE[1] == 0 && vb_count == 1);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 2 && vb_seen[1] == 0);            // only PSC0, no PSC1
  CHECK(VB_QUEUE[1] == 0);

  // Buffer 0 start 0 is skipped including its end, value and control; buffer 1 sends PSC1.
  const uint32_t s1 = DT_VRAM + 0x4000, e1 = DT_VRAM + 0x4040, value1 = 0xDEADBEEFu;
  mf_entry(2, 0, 0xAAAAAAAAu, DT_VRAM + 0x5008, s1, value1, e1, 0x0000, MF_CONTROL);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 3 && GSP_QUEUE[1] == 0);
  same = 1;
  for (uint32_t a = s1; a < e1; a += 4) same &= *(volatile uint32_t*)a == value1;
  CHECK(same);
  CHECK(vram[s1 - DT_VRAM - 1] == 0 && vram[e1 - DT_VRAM] == 0 &&
        vram[0x5000] == 0 && vram[0x5007] == 0);
  CHECK(VB_QUEUE[1] == 0 && vb_count == 2);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 3 && vb_seen[2] == 1);            // PSC1

  // Both starts 0: result 0, every byte untouched, and no completion at the idle (a VBlank pair
  // comes instead).
  mf_entry(3, 0, 0x12345678u, DT_VRAM + 0x1040, 0, 0x9ABCDEF0u, DT_VRAM + 0x2048, 0, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(t_cmd()[0] == 0x000C0040u && t_cmd()[1] == 0);   // header, result
  CHECK(GSP_QUEUE[0] == 4 && GSP_QUEUE[1] == 0);
  CHECK(vram[0x1040] == 0 && vram[0x2048] == 0);
  CHECK(*(volatile uint32_t*)s0 == value0 && *(volatile uint32_t*)s1 == value1);
  CHECK(VB_QUEUE[1] == 0 && vb_count == 3);           // nothing before the idle
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 5 && vb_seen[3] == 2 && vb_seen[4] == 3);   // VBlank pair, no PSC
  PASS("gsp_memory_fill");
}
