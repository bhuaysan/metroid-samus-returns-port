#include "guest_test.h"

// The main thread calls ExitThread while a thread it created is alive, and that thread goes on
// running and ends the process. 3dbrew "Multi-threading", ExitThread: "Makes the currently
// running thread exit" - the main thread is not excepted.
static uint64_t stack[256];
static volatile uint32_t main_exited;

static void worker(uint32_t arg) {    // priority 0x31: runs only once main has exited
  (void)arg;
  CHECK(main_exited == 1);
  struct Regs e = {{0, 0, 0, 0, 0, 0}};   // CreateEvent: the process still answers calls
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  PASS("main_exit");
  t_exit();                           // ExitProcess
}

void test_main(void) {
  struct Regs c = {{0x31, (uint32_t)worker, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                 // CreateThread, processor -2
  CHECK(c.r[0] == 0);
  main_exited = 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                 // ExitThread: does not return
  t_print("FAIL main returned from ExitThread");
}
