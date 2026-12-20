#include "transfer_test.h"

// A tiled to tiled RGBA8 to RGBA8 DisplayTransfer with the 2x2 downscale (flags 0x02000020:
// bit 5 tiled->tiled, bits 24-25 = 2, input and output format 0) is acknowledged like the
// others: result 0, the GX queue empty, one PPF (id 4) per transfer when no thread can run, and
// no byte of either buffer written. The destination span is the halved image (w/2) x (h/2): a
// 256x512 input's output is 128x256 (0x20000 bytes), so the one at VRAM + 0x5E0000 ends exactly
// at VRAM's end 0x1F600000, where a full-size output (0x80000 bytes) would not fit (3dbrew
// "GPU/External Registers", Transfer flags and "Tiled to tiled"; gbatek "3DS GPU",
// GPU_MEMCOPY_DISPLAY_SIZE, "the output size is the same, unless downscale was used", and
// GPU_MEMCOPY_FLAGS bits 24-25, "2=WidthAndHeight/2"). A 64x32 input downscales to 32x16 at the
// linear heap's end.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* out = (volatile uint32_t*)(DT_LINEAR + 0x1800);
  for (uint32_t i = 0; i < 0x200; ++i) out[i] = 0x5A5AA5A5u ^ i;   // all 0x800 bytes

  dt_entry(0, DT_VRAM, DT_VRAM + 0x5E0000, DT_DIM(256, 512), DT_DIM(256, 512), 0x02000020);
  dt_entry(1, DT_VRAM, DT_LINEAR + 0x1800, DT_DIM(64, 32), DT_DIM(64, 32), 0x02000020);
  GSP_QUEUE[1] = 2;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 2 && GSP_QUEUE[1] == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 2 && vb_seen[0] == 4 && vb_seen[1] == 4);   // two PPFs, no VBlank

  uint32_t same = 1;
  for (uint32_t i = 0; i < 0x200; ++i) same &= out[i] == (0x5A5AA5A5u ^ i);
  CHECK(same);
  PASS("gsp_transfer_tiled");
}
