#include "guest_test.h"

// dsp::DSP, the four setup commands before the first pipe write (3dbrew "DSP Services",
// https://www.3dbrew.org/wiki/DSP_Services): LoadComponent answers result 0 and "loaded" 1
// without running the component; RegisterInterruptEvents keeps the caller's event for interrupt
// 2, channel 2; GetSemaphoreEventHandle hands out a new event; SetSemaphoreMask answers 0.
static uint8_t component[0x40] __attribute__((aligned(8)));   // not read by the DSP

static uint32_t send(uint32_t session) {              // svc 0x32 SendSyncRequest
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;                               // GetServiceHandle("dsp::DSP")
  cmd[1] = 0x3A707364u;
  cmd[2] = 0x5053443Au;
  cmd[3] = 8;
  cmd[4] = 0;
  CHECK(send(c.r[1]) == 0 && cmd[1] == 0);
  const uint32_t dsp = cmd[3];

  cmd[0] = 0x001100C2u;                               // LoadComponent
  cmd[1] = sizeof component;
  cmd[2] = 0x000000FFu;                               // program mask
  cmd[3] = 0x000100FFu;                               // data mask; the upper half is not read
  cmd[4] = (sizeof component << 4) | 0xA;
  cmd[5] = (uint32_t)component;
  CHECK(send(dsp) == 0);
  CHECK(cmd[0] == 0x00110082u);                       // 2 normal words, 2 translate words
  CHECK(cmd[1] == 0 && cmd[2] == 1);                  // result, component loaded
  CHECK(cmd[3] == ((sizeof component << 4) | 0xA) && cmd[4] == (uint32_t)component);

  struct Regs e = {{0, 1, 0, 0, 0, 0}};               // CreateEvent, reset type 1 = STICKY
  svc_call(0x17, &e);
  cmd[0] = 0x00150082u;                               // RegisterInterruptEvents
  cmd[1] = 2;                                         // interrupt: pipes
  cmd[2] = 2;                                         // channel: audio
  cmd[3] = 0;
  cmd[4] = e.r[1];
  CHECK(send(dsp) == 0);
  CHECK(cmd[0] == 0x00150040u && cmd[1] == 0);

  cmd[0] = 0x00160000u;                               // GetSemaphoreEventHandle
  CHECK(send(dsp) == 0);
  CHECK(cmd[0] == 0x00160042u && cmd[1] == 0 && cmd[2] == 0);
  const uint32_t sem = cmd[3];
  CHECK(sem != 0 && sem != e.r[1] && sem != dsp);
  struct Regs s = {{sem, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent: it is an event
  CHECK(s.r[0] == 0);
  uint32_t h = sem;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN returns at once
  CHECK(w.r[0] == 0 && w.r[1] == 0);

  cmd[0] = 0x00170040u;                               // SetSemaphoreMask
  cmd[1] = 0xABCD2000u;                               // a halfword; the upper half is not read
  CHECK(send(dsp) == 0);
  CHECK(cmd[0] == 0x00170040u && cmd[1] == 0);

  struct Regs x = {{e.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                 // the interrupt event handle is still open
  CHECK(x.r[0] == 0);
  PASS("dsp");
}
