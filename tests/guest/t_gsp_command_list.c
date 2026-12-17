#include "guest_test.h"

// GX command 1, ProcessCommandList, is acknowledged without running the list. It counts as
// finished at once: GSP writes P3D (id 5) after the unread entries of client 0's interrupt
// queue, adds 1 to the count and signals the relay event.
static uint32_t list[8] __attribute__((aligned(8)));   // a command list GSP does not read

static void process(volatile uint32_t* entry, uint32_t header) {
  entry[0] = header;                                  // 1 = ProcessCommandList
  entry[1] = (uint32_t)list; entry[2] = sizeof list;
  entry[3] = 0; entry[4] = 0; entry[5] = 0; entry[6] = 0;
  entry[7] = 0;                                       // no flush
}

static uint32_t trigger(uint32_t gsp) {               // TriggerCmdReqQueue
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000C0000u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

static uint32_t wait(uint32_t event) {                // returns only if the event is signalled
  uint32_t h = event;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN, no timeout
  return w.r[0];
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
  svc_call(0x17, &e);                                 // CreateEvent, ONESHOT
  cmd[0] = 0x00130042u; cmd[1] = 1; cmd[2] = 0; cmd[3] = e.r[1];
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);                                 // RegisterInterruptRelayQueue
  struct Regs m = {{cmd[4], 0x10000000u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);                                 // MapMemoryBlock
  CHECK(m.r[0] == 0);
  volatile uint8_t* queue = (volatile uint8_t*)0x10000800u;   // client 0's GX queue
  volatile uint32_t* entries = (volatile uint32_t*)0x10000820u;
  volatile uint8_t* interrupts = (volatile uint8_t*)0x10000000u;   // its interrupt queue

  process(entries, 0x01000101u);                      // header byte 3 set: "fail if busy"
  queue[1] = 1;
  CHECK(trigger(gsp) == 0);
  CHECK(cmd[0] == 0x000C0040u && cmd[1] == 0);        // header, result
  CHECK(queue[0] == 1 && queue[1] == 0);              // the GX queue is empty
  CHECK(interrupts[0] == 0 && interrupts[1] == 1);    // index 0, count 1
  CHECK(interrupts[0xC] == 5);                        // P3D
  CHECK(wait(e.r[1]) == 0);                           // the relay event was signalled

  interrupts[0] = 0x33; interrupts[1] = 0;            // as if the reader had taken 0x33 entries
  interrupts[0xC] = 0;
  process(entries + 8 * 1, 1);                        // two lists in one request
  process(entries + 8 * 2, 1);
  queue[1] = 2;
  CHECK(trigger(gsp) == 0 && cmd[1] == 0);
  CHECK(queue[0] == 3 && queue[1] == 0);
  CHECK(interrupts[0] == 0x33 && interrupts[1] == 2); // the index is the reader's
  CHECK(interrupts[0xC + 0x33] == 5);                 // the last entry,
  CHECK(interrupts[0xC] == 5);                        // then the first: 0x34 wraps to 0
  CHECK(interrupts[2] == 0 && interrupts[3] == 0);    // missed and flags untouched
  CHECK(wait(e.r[1]) == 0);
  PASS("gsp_command_list");
}
