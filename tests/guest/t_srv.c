#include "guest_test.h"

static uint32_t send(uint32_t session) {
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                  // ConnectToPort
  CHECK(c.r[0] == 0);
  const uint32_t srv = c.r[1];
  CHECK(srv != 0);
  uint32_t* cmd = t_cmd();

  cmd[0] = 0x00010002u; cmd[1] = 0x20; cmd[2] = 0;     // RegisterClient
  CHECK(send(srv) == 0);
  CHECK(cmd[0] == 0x00010040u);
  CHECK(cmd[1] == 0);

  cmd[0] = 0x00020000u;                                // EnableNotification
  CHECK(send(srv) == 0);
  CHECK(cmd[0] == 0x00020042u);
  CHECK(cmd[1] == 0);
  const uint32_t notify = cmd[3];
  CHECK(notify != 0 && notify != srv);

  cmd[0] = 0x00050100u;                                // GetServiceHandle("APT:A")
  cmd[1] = 0x3A545041u;                                // "APT:"
  cmd[2] = 0xA5A50041u;                                // "A", a zero, then two leftover bytes (not zeros)
  cmd[3] = 5;
  cmd[4] = 0;
  CHECK(send(srv) == 0);
  CHECK(cmd[0] == 0x00050042u);
  CHECK(cmd[1] == 0);
  const uint32_t apt = cmd[3];
  CHECK(apt != 0 && apt != srv && apt != notify);

  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                  // an arbiter is not a session
  CHECK(send(a.r[1]) & 0x80000000u);
  CHECK(send(0x12345678u) & 0x80000000u);              // neither is a number
  CHECK(send(0) & 0x80000000u);                        // and 0 is never a handle

  struct Regs x = {{srv, 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                  // CloseHandle
  CHECK(x.r[0] == 0);
  CHECK(send(srv) & 0x80000000u);                      // a closed session is gone
  PASS("srv");
}
