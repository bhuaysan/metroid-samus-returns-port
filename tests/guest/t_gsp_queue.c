#include "guest_test.h"

// gsp::Gpu TriggerCmdReqQueue runs client 0's GX command queue in shared memory until it is
// empty: index + 1 (modulo 15) and count - 1 per command. The only command is 5,
// FlushCacheRegions, which has nothing to flush here and raises no interrupt.
static uint8_t buffer[0x40];

static void flush(volatile uint32_t* entry, uint32_t size0, uint32_t size1) {
  entry[0] = 5;                                       // FlushCacheRegions
  entry[1] = (uint32_t)buffer; entry[2] = size0;
  entry[3] = (uint32_t)buffer; entry[4] = size1;      // a size of 0 ends the list
  entry[5] = 0; entry[6] = 0;
}

static uint32_t trigger(uint32_t gsp) {               // TriggerCmdReqQueue
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000C0000u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707367u; cmd[2] = 0x7570473Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);                                 // GetServiceHandle("gsp::Gpu")
  const uint32_t gsp = cmd[3];
  cmd[0] = 0x00160042u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0xFFFF8001u;
  struct Regs a = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &a);                                 // AcquireRight
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // CreateEvent
  cmd[0] = 0x00130042u; cmd[1] = 1; cmd[2] = 0; cmd[3] = e.r[1];
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);                                 // RegisterInterruptRelayQueue
  struct Regs m = {{cmd[4], 0x10000000u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);                                 // MapMemoryBlock
  CHECK(m.r[0] == 0);
  volatile uint8_t* queue = (volatile uint8_t*)0x10000800u;   // client 0's queue
  volatile uint32_t* entries = (volatile uint32_t*)0x10000820u;
  volatile uint32_t* interrupts = (volatile uint32_t*)0x10000000u;

  flush(entries, 0x40, 0);                            // one command in entry 0
  queue[1] = 1;
  CHECK(trigger(gsp) == 0);
  CHECK(cmd[0] == 0x000C0040u && cmd[1] == 0);        // header, result
  CHECK(queue[0] == 1 && queue[1] == 0);              // index 1, count 0

  flush(entries + 8 * 1, 0x10, 0x10);                 // entries 1 and 2
  flush(entries + 8 * 2, 0x20, 0);
  queue[1] = 2;
  CHECK(trigger(gsp) == 0 && cmd[1] == 0);
  CHECK(queue[0] == 3 && queue[1] == 0);              // both ran

  queue[0] = 14;                                      // the last entry, then entry 0
  flush(entries + 8 * 14, 0x40, 0);
  flush(entries, 0x40, 0);
  queue[1] = 2;
  CHECK(trigger(gsp) == 0 && cmd[1] == 0);
  CHECK(queue[0] == 1 && queue[1] == 0);              // index 15 wraps to 0
  CHECK(queue[2] == 0 && queue[3] == 0);              // status and flags untouched
  CHECK(interrupts[0] == 0 && interrupts[3] == 0);    // no interrupt was written
  PASS("gsp_queue");
}
