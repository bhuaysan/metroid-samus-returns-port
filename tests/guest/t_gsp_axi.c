#include "gsp_test.h"

// gsp::Gpu SetAxiConfigQoSMode (3dbrew "GSPGPU:SetAxiConfigQoSMode",
// https://www.3dbrew.org/wiki/GSPGPU:SetAxiConfigQoSMode): word 1 has tidemark in bits 2-0 and
// access control in bits 15-8; the reply is header code and result code. 3dbrew "GSP Services"
// (https://www.3dbrew.org/wiki/GSP_Services) lists no GSP rights required. No QoS state exists
// here, so an accepted value changes no interrupt queue entry or event and leaves the words
// after the reply result untouched.
#define TIMEOUT 0x09401BFEu

static void axi(uint32_t gsp, uint32_t value, volatile uint8_t* queue, uint32_t event) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00100040u; cmd[1] = value;
  cmd[2] = 0xA5A5A501u; cmd[3] = 0xA5A5A502u; cmd[4] = 0xA5A5A503u; cmd[5] = 0xA5A5A504u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0);
  CHECK(cmd[0] == 0x00100040u);             // reply header
  CHECK(cmd[1] == 0);                       // result
  CHECK(cmd[2] == 0xA5A5A501u && cmd[3] == 0xA5A5A502u &&
        cmd[4] == 0xA5A5A503u && cmd[5] == 0xA5A5A504u);
  for (uint32_t i = 0; i < 0x40; ++i) CHECK(queue[i] == 0xA5);
  struct Regs w = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x24, &w);                       // WaitSynchronization1, timeout 0
  CHECK(w.r[0] == TIMEOUT);                 // the event is still unsignalled
}

void test_main(void) {
  const uint32_t gsp = gsp_session();       // no AcquireRight
  const uint32_t event = gsp_new_event();
  CHECK(gsp_map(gsp_register(gsp, 1, 0, event)) == 0);
  volatile uint8_t* interrupts = (volatile uint8_t*)0x10000000u;
  for (uint32_t i = 0; i < 0x40; ++i) interrupts[i] = 0xA5;
  axi(gsp, 0x205u, interrupts, event);      // the game's value
  axi(gsp, 0u, interrupts, event);
  axi(gsp, 0x0000FF07u, interrupts, event);
  PASS("gsp_axi");
}
