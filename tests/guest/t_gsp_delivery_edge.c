#include "transfer_test.h"

// The interrupt queue's index byte may be 0x33, the last entry (0x34 is one past it:
// s_gsp_delivery_index; 3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue), and a P3D raised at index 0x33
// is legal, as is one raised with 0x33 entries unread (the last free entry). Each case ends with
// the reader having taken the ids and the index gone round to 0.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);

  // A pending PPF delivered when the index is 0x33: written to the last entry.
  VB_QUEUE[0] = 0x33;
  dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 1 && vb_seen[0] == 4);
  CHECK(VB_QUEUE[0] == 0 && VB_QUEUE[1] == 0);

  // A P3D (ProcessCommandList) raised at once when the index is 0x33.
  VB_QUEUE[0] = 0x33;
  volatile uint32_t* list = (volatile uint32_t*)DT_LINEAR;
  list[0] = 0; list[1] = 0;
  volatile uint32_t* e = GSP_ENTRY(GSP_QUEUE[0]);
  e[0] = 0x01000101u; e[1] = DT_LINEAR; e[2] = 8; e[3] = 0; e[4] = 0; e[5] = 0; e[6] = 0; e[7] = 0;
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 2 && vb_seen[1] == 5);
  CHECK(VB_QUEUE[0] == 0 && VB_QUEUE[1] == 0);

  // A P3D raised with 0x33 entries unread: the last free one. The reader then takes all 0x34.
  VB_QUEUE[0] = 0;
  VB_QUEUE[1] = 0x33;
  GSP_QUEUE[1] = 1;
  e = GSP_ENTRY(GSP_QUEUE[0]);
  e[0] = 0x01000101u; e[1] = DT_LINEAR; e[2] = 8; e[3] = 0; e[4] = 0; e[5] = 0; e[6] = 0; e[7] = 0;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 2 + 0x34 && VB_QUEUE[0xC + 0x33] == 5);
  CHECK(VB_QUEUE[0] == 0 && VB_QUEUE[1] == 0);
  PASS("gsp_delivery_edge");
}
