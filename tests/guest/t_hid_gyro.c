#include "hid_test.h"

// GetGyroscopeLowCalibrateParam: result 0, words 2-6 the nine s16 of the page, per axis zero
// point 0, unit points +468 and -468, then a zero halfword (3dbrew
// "HID:GetGyroscopeLowCalibrateParam"). GetGyroscopeLowRawToDpsCoefficient: result 0, word 2 the
// float 1.0 (bits 0x3F800000; 3dbrew "HID:GetGyroscopeLowRawToDpsCoefficient"). Nothing beyond.
void test_main(void) {
  const uint32_t hid = hid_session();
  uint32_t* cmd = t_cmd();
  for (int i = 0; i < 10; ++i) cmd[i] = 0xA5A5A5A5u;
  cmd[0] = 0x00160000u;                               // GetGyroscopeLowCalibrateParam
  CHECK(hid_send(hid) == 0);
  CHECK(cmd[0] == 0x00160180u && cmd[1] == 0);        // header, result 0
  const int16_t* p = (const int16_t*)&cmd[2];
  for (int a = 0; a < 9; a += 3)                      // x, z, y: zero, positive, negative
    CHECK(p[a] == 0 && p[a + 1] == 468 && p[a + 2] == -468);
  CHECK(p[9] == 0);                                   // the padding halfword of word 6
  CHECK(cmd[7] == 0xA5A5A5A5u);                       // nothing beyond the reply
  for (int i = 0; i < 10; ++i) cmd[i] = 0xA5A5A5A5u;
  cmd[0] = 0x00150000u;                               // GetGyroscopeLowRawToDpsCoefficient
  CHECK(hid_send(hid) == 0);
  CHECK(cmd[0] == 0x00150080u && cmd[1] == 0);
  CHECK(cmd[2] == 0x3F800000u);                       // 1.0f
  CHECK(cmd[3] == 0xA5A5A5A5u);
  PASS("hid_gyro");
}
