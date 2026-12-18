#include "dma_test.h"

// VRAM is mapped at start, zero-filled, and read-only (3dbrew "Memory layout",
// https://www.3dbrew.org/wiki/Memory_layout; the read-only mapping is the ASSUMPTION in
// runtime/hle/ipc_gsp.cpp). GX command 0, RequestDMA, copies its bytes into VRAM (3dbrew "GSP
// Shared Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, RequestDMA). Its completion
// queues DMA (id 6) when no guest thread can run, like a DisplayTransfer's PPF (Interrupt Queue
// on the same page).
void test_main(void) {
  volatile uint32_t* vram = (volatile uint32_t*)DT_VRAM;
  volatile uint8_t* vb = (volatile uint8_t*)DT_VRAM;
  uint32_t zero = 1;                                  // all 0x600000 bytes read as 0
  for (uint32_t i = 0; i < 0x600000u / 4; ++i) zero &= vram[i] == 0;
  CHECK(zero);
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint8_t* mem = (volatile uint8_t*)DT_LINEAR;
  for (uint32_t i = 0; i < 0x2000; ++i) mem[i] = (uint8_t)(i * 7 + 1);   // never 0 below 0x100

  // From the linear heap into VRAM, flush 1.
  dma_entry(0, DT_LINEAR + 0x100, DT_VRAM + 0x4B040, 0x580, 1);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(t_cmd()[0] == 0x000C0040u && t_cmd()[1] == 0);   // header, result
  CHECK(GSP_QUEUE[0] == 1 && GSP_QUEUE[1] == 0);      // the GX queue is empty
  uint32_t same = 1;
  for (uint32_t i = 0; i < 0x580; ++i) same &= vb[0x4B040 + i] == mem[0x100 + i];
  CHECK(same);
  CHECK(vb[0x4B03F] == 0 && vb[0x4B5C0] == 0);       // nothing around it
  CHECK(VB_QUEUE[1] == 0 && vb_count == 0);           // DMA waits until no thread can run
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 1 && vb_seen[0] == 6);            // DMA, and no VBlank with it

  // Three in one request, each completion in the order the commands finished: an odd source
  // and size, no flush, ending at the last byte of VRAM; a DisplayTransfer; then a copy from
  // VRAM to VRAM of the first copy's bytes.
  dma_entry(1, DT_LINEAR + 1, DT_VRAM + 0x5FFF01, 0xFF, 0);
  dt_entry(2, DT_VRAM, DT_LINEAR + 0x1000, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  dma_entry(3, DT_VRAM + 0x4B040, DT_VRAM + 0x100000, 0x580, 1);
  GSP_QUEUE[1] = 3;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 4 && GSP_QUEUE[1] == 0 && VB_QUEUE[1] == 0);
  same = vb[0x5FFF00] == 0;
  for (uint32_t i = 0; i < 0xFF; ++i) same &= vb[0x5FFF01 + i] == mem[1 + i];
  for (uint32_t i = 0; i < 0x580; ++i) same &= vb[0x100000 + i] == mem[0x100 + i];
  CHECK(same);
  CHECK(vb[0xFFFFF] == 0 && vb[0x100580] == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 4 && vb_seen[1] == 6 && vb_seen[2] == 4 && vb_seen[3] == 6);
  same = 1;                                           // no source byte changed
  for (uint32_t i = 0; i < 0x2000; ++i) same &= mem[i] == (uint8_t)(i * 7 + 1);
  CHECK(same);
  PASS("gsp_request_dma");
}
