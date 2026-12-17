#include "dsp_test.h"

// dsp::DSP, the pipe-2 handshake and GetHeadphoneStatus, in order.
// LoadComponent maps DSP memory; WriteProcessPipe queues the pipe-2 answer table (count 15 and 15
// structure addresses); the next SetSemaphore 0x4000 signals the pipe event; Convert gives
// (a << 1) + 0x1FF40000; GetHeadphoneStatus answers "not inserted".
static const uint16_t kAnswer[15] = {0x8000, 0x8002, 0x8902, 0x8992, 0x8B12, 0x8B70, 0x93B0,
                                     0x94F0, 0x9EF0, 0xA6D0, 0xA800, 0xACCC, 0xB198, 0xB664,
                                     0xBB30};
// The least span of each structure checked below, in DSP address units; 0 where none is
// checked.
static const uint32_t kLeast[15] = {2, 0x1200, 0x120, 0x300, 0xBC, 0x1080, 0x280, 0x1400,
                                    0xFC0, 0x260, 0, 0, 0, 0, 0};

static uint32_t read_pipe(uint32_t dsp, void* to, uint32_t size) {   // returns the read size
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001000C0u;                               // ReadPipeIfPossible, channel 2, peer 0
  cmd[1] = 2;
  cmd[2] = 0;
  cmd[3] = 0xABCD0000u | size;                        // a halfword; the upper half is not read
  cmd[0x40] = (size << 14) | 2;                       // the static buffer at +0x100
  cmd[0x41] = (uint32_t)to;
  CHECK(dsp_send(dsp) == 0);
  CHECK(cmd[0] == 0x00100082u && cmd[1] == 0);
  CHECK(cmd[3] == ((cmd[2] << 14) | 2) && cmd[4] == (uint32_t)to);
  return cmd[2];
}

void test_main(void) {
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  volatile uint32_t* mem = (volatile uint32_t*)0x1FF00000u;   // DSP memory, 0x80000 bytes
  CHECK(mem[0] == 0 && mem[0x7FFFC / 4] == 0);
  mem[0x7FFFC / 4] = 0x12345678u;
  CHECK(mem[0x7FFFC / 4] == 0x12345678u);

  uint32_t* cmd = t_cmd();
  dsp_write_pipe(dsp, 2, 0);                          // WriteProcessPipe, the start-up value
  CHECK(cmd[0] == 0x000D0040u && cmd[1] == 0);
  dsp_set_semaphore(dsp, 0xABCD4000u);                // a halfword; the upper half is not read
  CHECK(cmd[0] == 0x00070040u && cmd[1] == 0);
  uint32_t h = event;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // signalled: the wait returns at once
  CHECK(w.r[0] == 0 && w.r[1] == 0);
  struct Regs c = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);                                 // ClearEvent

  uint16_t count = 0, addr[16];
  CHECK(read_pipe(dsp, &count, 2) == 2 && count == 15);
  CHECK(read_pipe(dsp, addr, 32) == 30);              // 32 asked, 30 queued
  CHECK(read_pipe(dsp, addr, 2) == 0);                // nothing left
  for (int i = 0; i < 15; ++i) {
    const uint32_t a = addr[i];
    dsp_convert(dsp, a);
    CHECK(cmd[0] == 0x000C0080u && cmd[1] == 0 && cmd[2] == 0x1FF40000u + 2u * a);
    const uint32_t start = cmd[2];
    dsp_convert(dsp, a | 0x10000u);                   // the second area
    CHECK(cmd[1] == 0 && cmd[2] == start + 0x20000u);
    const uint32_t end = i < 14 ? 0x1FF40000u + 2u * addr[i + 1] : 0x1FF58000u;
    CHECK(start >= 0x1FF50000u && (start & 3) == 0 && end > start && end <= 0x1FF58000u);
    CHECK(end - start >= kLeast[i]);
    CHECK(a == kAnswer[i]);
  }
  dsp_set_semaphore(dsp, 0x4000);                     // a second SetSemaphore: result 0
  CHECK(cmd[1] == 0);
  cmd[0] = 0x001F0000u;                               // GetHeadphoneStatus
  CHECK(dsp_send(dsp) == 0);
  CHECK(cmd[0] == 0x001F0080u && cmd[1] == 0 && cmd[2] == 0);   // result 0, not inserted
  PASS("dsp_pipe");
}
