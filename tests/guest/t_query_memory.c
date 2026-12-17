#include "guest_test.h"

static struct Regs query(uint32_t addr) {
  struct Regs a = {{0, 0, addr, 0, 0, 0}};
  svc_call(0x02, &a);
  return a;
}

void test_main(void) {
  struct Regs q = query(0x0FFFFFFFu);                // last byte of the fixture stack
  CHECK(q.r[0] == 0);
  CHECK(q.r[1] == 0x0FFFC000u);
  CHECK(q.r[2] == 0x4000u);
  CHECK(q.r[3] == 3);
  CHECK(q.r[4] != 0);

  q = query(0x0FFFB000u);                            // one page below the fixture stack
  CHECK(q.r[0] == 0);
  CHECK(q.r[4] == 0);

  q = query(0x00110000u);                            // the fixture image
  CHECK(q.r[0] == 0);
  CHECK(q.r[4] != 0);
  CHECK(q.r[1] == 0x00110000u);

  q = query(0x1FF80000u);                            // the configuration and shared pages
  CHECK(q.r[0] == 0);
  CHECK(q.r[1] == 0x1FF80000u);
  CHECK(q.r[2] == 0x2000u);
  CHECK(q.r[3] == 1);
  CHECK(q.r[4] != 0);

  q = query(0x1FF82000u);                            // the thread-local area
  CHECK(q.r[0] == 0);
  CHECK(q.r[1] == 0x1FF82000u);
  CHECK(q.r[3] == 3);
  CHECK(q.r[4] != 0);

  q = query(0x1F000000u);                            // VRAM
  CHECK(q.r[0] == 0);
  CHECK(q.r[1] == 0x1F000000u);
  CHECK(q.r[2] == 0x600000u);
  CHECK(q.r[3] == 1);
  CHECK(q.r[4] != 0);

  struct Regs h = {{3, 0x08000000u, 0, 0x1000, 3, 0}};
  svc_call(0x01, &h);                                // commit one heap page
  CHECK(h.r[0] == 0 && h.r[1] == 0x08000000u);
  q = query(0x08000FFFu);
  CHECK(q.r[0] == 0);
  CHECK(q.r[1] == 0x08000000u);
  CHECK(q.r[2] == 0x1000u);
  CHECK(q.r[3] == 3);
  CHECK(q.r[4] != 0);

  struct Regs l = {{0x10003, 0, 0, 0x1000, 3, 0}};
  svc_call(0x01, &l);                                // commit one linear page
  CHECK(l.r[0] == 0 && l.r[1] == 0x30000000u);
  q = query(0x30000FFFu);
  CHECK(q.r[0] == 0);
  CHECK(q.r[1] == 0x30000000u);
  CHECK(q.r[2] == 0x1000u);
  CHECK(q.r[3] == 3);
  CHECK(q.r[4] != 0);

  struct Regs fh = {{1, 0x08000000u, 0, 0x1000, 0, 0}};
  svc_call(0x01, &fh);                               // free the heap page
  CHECK(fh.r[0] == 0);
  q = query(0x08000FFFu);
  CHECK(q.r[0] == 0 && q.r[4] == 0);

  struct Regs fl = {{1, 0x30000000u, 0, 0x1000, 0, 0}};
  svc_call(0x01, &fl);                               // free the linear page
  CHECK(fl.r[0] == 0);
  q = query(0x30000FFFu);
  CHECK(q.r[0] == 0 && q.r[4] == 0);

  PASS("query_memory");
}
