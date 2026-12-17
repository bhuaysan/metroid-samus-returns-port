#include "dsp_cache_test.h"

// dsp::DSP FlushDataCache and InvalidateDCache are answered with result 0 and change no byte: no
// data cache is modelled. Flush takes a buffer in this title's linear heap ("within the
// application GSP heap", 3dbrew "DSP:FlushDataCache",
// https://www.3dbrew.org/wiki/DSP:FlushDataCache, and "DSP:InvalidateDCache",
// https://www.3dbrew.org/wiki/DSP:InvalidateDCache); the reference also checks Invalidate in
// the program's own image and in DSP memory, as ipc_dsp.cpp accepts.
static uint8_t image_buffer[0x40] __attribute__((aligned(8)));

void test_main(void) {
  dc_linear();
  uint32_t event = 0;
  const uint32_t dsp = dsp_ready(&event);             // LoadComponent maps DSP memory
  volatile uint8_t* mem = (volatile uint8_t*)DC_LINEAR;
  for (uint32_t i = 0; i < 0x2000; ++i) mem[i] = (uint8_t)(i * 5 + 3);
  for (uint32_t i = 0; i < sizeof image_buffer; ++i) image_buffer[i] = (uint8_t)(i ^ 0x6C);

  // FlushDataCache: a 0xA80-byte range in the linear heap, and its last byte.
  CHECK(dc_call(dsp, 0x00130082u, DC_LINEAR + 0x100, 0xA80, 0, 0xFFFF8001u) == 0);
  CHECK(t_cmd()[0] == 0x00130040u && t_cmd()[1] == 0);
  CHECK(dc_call(dsp, 0x00130082u, DC_LINEAR + 0x1FFF, 1, 0, 0xFFFF8001u) == 0);
  CHECK(t_cmd()[0] == 0x00130040u && t_cmd()[1] == 0);

  // InvalidateDCache: the program's image, the linear heap, DSP memory.
  CHECK(dc_call(dsp, 0x00140082u, (uint32_t)image_buffer, sizeof image_buffer, 0,
                0xFFFF8001u) == 0);
  CHECK(t_cmd()[0] == 0x00140040u && t_cmd()[1] == 0);
  CHECK(dc_call(dsp, 0x00140082u, DC_LINEAR, 0x2000, 0, 0xFFFF8001u) == 0);
  CHECK(t_cmd()[0] == 0x00140040u && t_cmd()[1] == 0);
  CHECK(dc_call(dsp, 0x00140082u, 0x1FF00000u, 0x40, 0, 0xFFFF8001u) == 0);
  CHECK(t_cmd()[0] == 0x00140040u && t_cmd()[1] == 0);

  uint32_t same = 1;                                  // no byte changed
  for (uint32_t i = 0; i < 0x2000; ++i) same &= mem[i] == (uint8_t)(i * 5 + 3);
  for (uint32_t i = 0; i < sizeof image_buffer; ++i)
    same &= image_buffer[i] == (uint8_t)(i ^ 0x6C);
  CHECK(same);
  PASS("dsp_cache");
}
