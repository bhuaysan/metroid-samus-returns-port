#include "guest_test.h"

// svc 0x13 CreateMutex. The saved 3dbrew "SVC" page lists
// CreateMutex(Handle* mutex, bool initialLocked), but the saved Kernel ABI page has no 0x13
// register row. The game's only site saves r0, passes its stack output word in r0 and 0 in r1,
// issues svc 0x13, and stores the returned r1 into the saved r0 (docs/titles/msr.md, section 11).
// So r0 is the result (not a handle to write), r1 is initially locked in and the mutex handle
// out, and no guest memory is written through r0. Only initially unlocked is implemented.
void test_main(void) {
  uint32_t output1 = 0x5A5A1234u;
  struct Regs a = {{(uint32_t)&output1, 0, 0, 0, 0, 0}};
  svc_call(0x13, &a);                                 // CreateMutex, initially unlocked
  CHECK(a.r[0] == 0);
  CHECK(a.r[1] != 0);
  CHECK(output1 == 0x5A5A1234u);                      // r0 was not a pointer to write through
  const uint32_t first = a.r[1];

  uint32_t output2 = 0x5A5A5678u;
  struct Regs b = {{(uint32_t)&output2, 0, 0, 0, 0, 0}};
  svc_call(0x13, &b);                                 // CreateMutex, initially unlocked
  CHECK(b.r[0] == 0);
  CHECK(b.r[1] != 0 && b.r[1] != first);              // two mutexes, two handles
  CHECK(output2 == 0x5A5A5678u);
  const uint32_t second = b.r[1];

  uint32_t handles[1] = {first};
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)handles, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN, no timeout
  CHECK(w.r[0] == 0);
  CHECK(w.r[1] == 0);                                 // the first mutex woke it

  struct Regs rel = {{first, 0, 0, 0, 0, 0}};
  svc_call(0x14, &rel);                               // ReleaseMutex
  CHECK(rel.r[0] == 0);

  struct Regs c1 = {{first, 0, 0, 0, 0, 0}};
  svc_call(0x23, &c1);                                // CloseHandle
  CHECK(c1.r[0] == 0);
  struct Regs c2 = {{second, 0, 0, 0, 0, 0}};
  svc_call(0x23, &c2);                                // CloseHandle
  CHECK(c2.r[0] == 0);
  PASS("create_mutex");
}
