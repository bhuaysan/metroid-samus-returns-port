// frames: 6
#include "hid_test.h"
#include "transfer_test.h"

// An anchor of --input-script that never comes is reported at --frames end. The script
// (f_input_anchor_miss.input) waits for "@ open /never.bin", which this program never opens, and
// holds one line after it; the run ends at frame 6 with the line
// "guest: input anchor 1 open /never.bin never seen; 1 script lines not held" before END
// (tests/guest/run.sh checks it).
static uint32_t pad_event[2], pad_done;
static uint64_t pad_stack[256];

static void pad_thread(uint32_t arg) {                // as f_input_anchor.c: a frame is over
  (void)arg;
  for (;;) {
    vb_wait(pad_event[0]);
    vb_wait(pad_event[1]);
    struct Regs s = {{pad_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);
  }
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  const uint32_t block = t_cmd()[3];
  pad_event[0] = t_cmd()[4];
  pad_event[1] = t_cmd()[5];
  CHECK(hid_map(block, 1) == 0);
  pad_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)pad_thread, 0, (uint32_t)(pad_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  CHECK(t.r[0] == 0);
  PASS("input_anchor_miss");
  for (;;) vb_wait(pad_done);
}
