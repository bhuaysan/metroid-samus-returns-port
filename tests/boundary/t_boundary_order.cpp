// The order of next()'s two loads, forced, in one process: the app waits for frame 0 of a running
// guest, and between next()'s load of run_state and its load of frame_seq the hook below does
// what the guest does at its natural end — publishes its last frame, then sets kStopped. next()
// must return that frame, then kStopped for frame 1. With frame_seq loaded first it returned
// kStopped for frame 0: the last frame lost, the run reported clean. Deterministic: no thread, no
// timing.
#include <stdio.h>
#include <string.h>

static void guest_ends();
#define BOUNDARY_BETWEEN_LOADS() guest_ends()
#include "boundary.h"

namespace {

boundary::Map g_app, g_guest;
bool g_armed = false;

}  // namespace

static void guest_ends() {
  if (!g_armed) return;
  g_armed = false;
  static uint8_t frame[16];
  const uint32_t head[4] = {0x4D415246u, 0, 16, 0};  // "FRAM", frame 0, 16 bytes, no records
  memcpy(frame, head, 16);
  boundary::publish(g_guest, 0, frame, 16);
  boundary::set_state(g_guest, boundary::kStopped, 4);
}

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  char path[4096];
  snprintf(path, sizeof path, "%s/order.bin", argv[1]);
  const char* why;
  if (!boundary::create(path, 2000, &g_app, &why) || !boundary::attach(path, &g_guest, &why)) {
    printf("FAIL %s\n", why);
    return 1;
  }
  boundary::set_state(g_guest, boundary::kRunning, 0);
  const uint8_t* record;
  uint32_t size;
  bool bad;
  g_armed = true;
  const boundary::Next r0 = boundary::next(g_app, 0, &record, &size, &bad, &why);
  if (r0 == boundary::Next::kFrame) boundary::done(g_app, 0);   // as the app does
  const boundary::Next r1 = boundary::next(g_app, 1, &record, &size, &bad, &why);
  printf("order: frame 0 -> %d, frame 1 -> %d (0 frame, 1 stopped), frame_seq %u\n", int(r0),
         int(r1), g_app.control->frame_seq);
  unlink(path);
  if (r0 != boundary::Next::kFrame || r1 != boundary::Next::kStopped || bad) return 1;
  printf("PASS boundary_order\n");
  return 0;
}
