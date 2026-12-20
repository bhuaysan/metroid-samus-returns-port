#include "vblank_test.h"
#include "transfer_test.h"

// GSP loads the framebuffer info at a VBlank pair (runtime/hle/ipc_gsp.cpp,
// load_framebuffer_info): a screen whose header flag (byte 1 bit 0) is set gets byte 1 set to 0
// ("it sets flag to value 0", 3dbrew "GSP Shared Memory"); its index byte and entries stay, and
// a screen whose bit 0 is clear keeps byte 1 as it is.
#define TOP ((volatile uint8_t*)0x10000200u)
#define BOTTOM ((volatile uint8_t*)0x10000240u)

static void fill(volatile uint8_t* screen, uint8_t index, uint8_t flags) {
  screen[0] = index;
  screen[1] = flags;
  for (uint32_t i = 4; i < 0x40; ++i) screen[i] = (uint8_t)(i * 5 + index);
}
static void same(volatile const uint8_t* screen, uint8_t index, uint8_t flags) {
  CHECK(screen[0] == index && screen[1] == flags);
  for (uint32_t i = 4; i < 0x40; ++i) CHECK(screen[i] == (uint8_t)(i * 5 + index));
}

void test_main(void) {
  vb_setup(&vb_relay, 1, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  fill(TOP, 1, 0x03);                                 // flag set, another bit too
  fill(BOTTOM, 0, 0x02);                              // flag clear, another bit set
  CHECK(vb_wait(vb_done) == 0);                       // VBlank pair 1
  same(TOP, 1, 0);
  same(BOTTOM, 0, 0x02);
  fill(TOP, 0, 0);
  fill(BOTTOM, 1, 0x01);
  CHECK(vb_wait(vb_done) == 0);                       // VBlank pair 2
  same(TOP, 0, 0);
  same(BOTTOM, 1, 0);
  PASS("gsp_fbload");
}
