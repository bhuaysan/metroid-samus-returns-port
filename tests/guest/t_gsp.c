#include "guest_test.h"

// gsp::Gpu GetServiceHandle, AcquireRight and RegisterInterruptRelayQueue: AcquireRight with
// flag 0 for the current process answers result 0; RegisterInterruptRelayQueue with flags 1
// and an event answers result 0x2A07 (measured in Azahar, ipc_gsp.cpp kRelayFirstResult), thread
// index 0 and a new handle to the shared memory block.
static uint32_t send(uint32_t session) {              // svc 0x32 SendSyncRequest
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  CHECK(c.r[0] == 0);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;                               // GetServiceHandle("gsp::Gpu")
  cmd[1] = 0x3A707367u;
  cmd[2] = 0x7570473Au;
  cmd[3] = 8;
  cmd[4] = 0;
  CHECK(send(c.r[1]) == 0 && cmd[1] == 0);
  const uint32_t gsp = cmd[3];

  cmd[0] = 0x00160042u;                               // AcquireRight
  cmd[1] = 0;                                         // flag
  cmd[2] = 0;                                         // descriptor: one handle, copied
  cmd[3] = 0xFFFF8001u;                               // the current process
  CHECK(send(gsp) == 0);
  CHECK(cmd[0] == 0x00160040u && cmd[1] == 0);        // header, result

  struct Regs e = {{0, 0, 0, 0, 0, 0}};               // CreateEvent, reset type 0 = ONESHOT
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  cmd[0] = 0x00130042u;                               // RegisterInterruptRelayQueue
  cmd[1] = 1;                                         // flags
  cmd[2] = 0;
  cmd[3] = e.r[1];                                    // the event
  CHECK(send(gsp) == 0);
  CHECK(cmd[0] == 0x00130082u);                       // 2 normal words, 2 translate words
  CHECK(cmd[1] == 0x2A07u && cmd[2] == 0);            // result (ipc_gsp.cpp), thread index
  CHECK(cmd[3] == 0);                                 // descriptor: one handle, copied
  const uint32_t shared = cmd[4];
  CHECK(shared != 0 && shared != e.r[1] && shared != gsp);
  struct Regs x = {{shared, 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                 // CloseHandle: it was an open handle
  CHECK(x.r[0] == 0);
  struct Regs y = {{e.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x23, &y);                                 // the event handle is still open
  CHECK(y.r[0] == 0);
  PASS("gsp");
}
