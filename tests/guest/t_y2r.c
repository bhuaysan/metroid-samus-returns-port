#include "guest_test.h"
// y2r:u as the service answers it (ipc_y2r.cpp): GetServiceHandle, PingProcess (Connected
// Number 1), DriverInitialize and DriverFinalize. SetTransferEndInterrupt(1), then
// GetTransferEndEvent, a STICKY event y2r keeps: asked again, it names the same event.
// StopConversion and IsBusyConversion until 0, then the settings: input format 1, output
// format 1, rotation 0, block alignment 1, the line width and lines, standard coefficient 2,
// alpha 0xFF, the Y, U and V buffers and the output.
// StartConversion then converts a 16x16 picture, black but for 2x2 blocks of BT.601's red
// (Y 81, Cb 90, Cr 240), blue (41, 240, 110) and white (235, 128, 128) and one grey pixel
// (126, 128, 128), into a 32-wide RGB8 texture, and signals the event. The expected bytes are
// worked out by hand: BT.601's limited-range inverse (R = 1.164 (Y-16) + 1.596 (Cr-128), ...)
// clipped, gives (255,0,0), (0,0,255), (255,255,255), (128,128,128) and black; in memory B, G, R
// (the RGB8 texture order); pixel (x, y) at 3 x ((y/8) x 128 + (x/8) x 64 + Morton(x%8, y%8))
// in the output stream, whose 384-byte units lie 768 bytes apart (unit 16x3x8, gap
// (32-16)x3x8). The rows' gap bytes in the Y plane and the texture's right half are not touched.
static uint32_t y2r;
static uint32_t send1(uint32_t header, uint32_t word) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header;
  cmd[1] = word;
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
static uint32_t send(uint32_t header) { return send1(header, 0); }
static uint32_t transfer(uint32_t header, const void* addr, uint32_t size, uint32_t unit,
                         uint32_t gap) {   // SetSendingY/U/V, SetReceiving
  uint32_t* cmd = t_cmd();
  cmd[0] = header; cmd[1] = (uint32_t)addr; cmd[2] = size; cmd[3] = unit; cmd[4] = gap;
  cmd[5] = 0; cmd[6] = 0xFFFF8001u;
  struct Regs q = {{y2r, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return q.r[0];
}
static uint8_t plane_y[24 * 16], plane_u[12 * 8], plane_v[12 * 8];   // 16x16 in rows 24 apart
static uint8_t texture[32 * 16 * 3];                                  // a 32-wide RGB8 texture
static void block(uint32_t x, uint32_t y, uint8_t Y, uint8_t U, uint8_t V) {   // a 2x2 block
  plane_y[y * 24 + x] = plane_y[y * 24 + x + 1] = Y;
  plane_y[(y + 1) * 24 + x] = plane_y[(y + 1) * 24 + x + 1] = Y;
  plane_u[(y / 2) * 12 + x / 2] = U;
  plane_v[(y / 2) * 12 + x / 2] = V;
}
static int bgr(uint32_t at, uint8_t b, uint8_t g, uint8_t r) {
  return texture[at] == b && texture[at + 1] == g && texture[at + 2] == r;
}
static uint32_t wait0(uint32_t handle) {             // WaitSynchronizationN, timeout 0
  uint32_t h = handle;
  struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A723279u; cmd[2] = 0x00000075u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);                                 // GetServiceHandle("y2r:u")
  CHECK(r.r[0] == 0 && cmd[1] == 0 && cmd[3] != 0);
  y2r = cmd[3];
  CHECK(send(0x002A0000u) == 0);                      // PingProcess
  CHECK(cmd[0] == 0x002A0080u && cmd[1] == 0 && (cmd[2] & 0xFF) == 1);
  CHECK(send(0x002B0000u) == 0);                      // DriverInitialize
  CHECK(cmd[0] == 0x002B0040u && cmd[1] == 0);
  CHECK(send(0x002C0000u) == 0);                      // DriverFinalize
  CHECK(cmd[0] == 0x002C0040u && cmd[1] == 0);
  CHECK(send(0x002B0000u) == 0);                      // again on the next wake-up
  CHECK(cmd[1] == 0);
  CHECK(send1(0x000D0040u, 1) == 0);                  // SetTransferEndInterrupt(enable)
  CHECK(cmd[0] == 0x000D0040u && cmd[1] == 0);
  CHECK(send(0x000F0000u) == 0);                      // GetTransferEndEvent
  CHECK(cmd[0] == 0x000F0042u && cmd[1] == 0 && cmd[2] == 0 && cmd[3] != 0);
  const uint32_t e1 = cmd[3];
  CHECK(send(0x000F0000u) == 0);                      // again: another handle, the same event
  CHECK(cmd[0] == 0x000F0042u && cmd[1] == 0 && cmd[3] != 0 && cmd[3] != e1);
  const uint32_t e2 = cmd[3];
  CHECK(wait0(e2) == 0x09401BFEu);                    // clear at first: the wait times out
  struct Regs sig = {{e1, 0, 0, 0, 0, 0}};
  svc_call(0x18, &sig);                               // SignalEvent through the first handle
  CHECK(sig.r[0] == 0);
  CHECK(wait0(e2) == 0 && wait0(e2) == 0);            // seen through the second; STICKY stays
  struct Regs clr = {{e2, 0, 0, 0, 0, 0}};
  svc_call(0x19, &clr);                               // ClearEvent on the signalled event
  CHECK(clr.r[0] == 0 && wait0(e1) == 0x09401BFEu);
  CHECK(send1(0x000D0040u, 0) == 0 && cmd[1] == 0);   // disable
  CHECK(send(0x00270000u) == 0);                      // StopConversion
  CHECK(cmd[0] == 0x00270040u && cmd[1] == 0);
  cmd[2] = 0xAAu;
  CHECK(send(0x00280000u) == 0);                      // IsBusyConversion: not busy
  CHECK(cmd[0] == 0x00280080u && cmd[1] == 0 && (cmd[2] & 0xFF) == 0);
  static const uint32_t words[][2] = {
      {0x00010040u, 1},  {0x00030040u, 1},  {0x00050040u, 0},  {0x00070040u, 1},
      {0x001A0040u, 16}, {0x001C0040u, 16}, {0x00200040u, 2},  {0x00220040u, 0xFF}};
  for (unsigned i = 0; i < sizeof words / sizeof words[0]; ++i) {
    CHECK(send1(words[i][0], words[i][1]) == 0);
    CHECK(cmd[0] == ((words[i][0] & 0xFFFF0000u) | 0x40u) && cmd[1] == 0);
  }
  CHECK(transfer(0x00100102u, plane_y, 16 * 16, 16, 24 - 16) == 0);   // SetSendingY
  CHECK(cmd[0] == 0x00100040u && cmd[1] == 0);
  CHECK(transfer(0x00110102u, plane_u, 8 * 8, 8, 12 - 8) == 0);       // SetSendingU
  CHECK(cmd[0] == 0x00110040u && cmd[1] == 0);
  CHECK(transfer(0x00120102u, plane_v, 8 * 8, 8, 12 - 8) == 0);       // SetSendingV
  CHECK(cmd[0] == 0x00120040u && cmd[1] == 0);
  CHECK(transfer(0x00180102u, texture, 16 * 16 * 3, 16 * 3 * 8, (32 - 16) * 3 * 8) == 0);
  CHECK(cmd[0] == 0x00180040u && cmd[1] == 0);                         // SetReceiving
  for (uint32_t i = 0; i < sizeof plane_y; ++i) plane_y[i] = (i % 24) < 16 ? 16 : 235;
  for (uint32_t i = 0; i < sizeof plane_u; ++i) plane_u[i] = plane_v[i] = (i % 12) < 8 ? 128 : 0;
  for (uint32_t i = 0; i < sizeof texture; ++i) texture[i] = 0xAA;
  block(2, 0, 81, 90, 240);                           // red at (2..3, 0..1)
  block(8, 2, 41, 240, 110);                          // blue at (8..9, 2..3)
  block(14, 14, 235, 128, 128);                       // white at (14..15, 14..15)
  plane_y[9 * 24 + 5] = 126;                          // grey at (5, 9)
  CHECK(send1(0x000D0040u, 1) == 0);                  // SetTransferEndInterrupt(enable)
  struct Regs clr2 = {{e1, 0, 0, 0, 0, 0}};
  svc_call(0x19, &clr2);
  CHECK(send(0x00260000u) == 0);                      // StartConversion
  CHECK(cmd[0] == 0x00260040u && cmd[1] == 0);
  CHECK(wait0(e2) == 0);                              // the transfer-end event is signalled
  CHECK(bgr(3 * 4, 0, 0, 255) && bgr(3 * 7, 0, 0, 255));          // red (2,0), (3,1)
  CHECK(bgr(3 * 72, 255, 0, 0) && bgr(3 * 75, 255, 0, 0));        // blue (8,2), (9,3)
  CHECK(bgr(768 + 372, 255, 255, 255));               // white (14,14): stream byte 756
  CHECK(bgr(768 + 381, 255, 255, 255));               // white (15,15): stream index 255
  CHECK(bgr(768 + 57, 128, 128, 128));                // grey (5,9): stream index 147
  CHECK(bgr(0, 0, 0, 0) && bgr(3 * 1, 0, 0, 0));      // black (0,0), (1,0)
  CHECK(bgr(768 + 3 * 18, 0, 0, 0));                  // black (4,9): beside the grey
  CHECK(texture[384] == 0xAA && texture[767] == 0xAA && texture[1152] == 0xAA &&
        texture[1535] == 0xAA);                       // the units' gaps
  // With the transfer-end interrupt disabled, a conversion leaves the event as it is
  // (StartConversion signals it only when SetTransferEndInterrupt enabled it).
  CHECK(send1(0x000D0040u, 0) == 0 && cmd[1] == 0);   // SetTransferEndInterrupt(disable)
  struct Regs clr3 = {{e1, 0, 0, 0, 0, 0}};
  svc_call(0x19, &clr3);                              // ClearEvent
  CHECK(clr3.r[0] == 0);
  CHECK(send(0x00260000u) == 0 && cmd[1] == 0);       // StartConversion
  CHECK(wait0(e2) == 0x09401BFEu);                    // not signalled: the wait times out
  PASS("y2r");
}
