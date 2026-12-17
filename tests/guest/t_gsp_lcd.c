#include "gsp_test.h"

// gsp::Gpu SetLcdForceBlack (3dbrew "GSPGPU:SetLcdForceBlack",
// https://www.3dbrew.org/wiki/GSPGPU:SetLcdForceBlack): word 1 is a u8 flag in its low byte,
// and the higher bytes are leftovers. Both 0 and a non-zero low byte answer header 0x000B0040
// and result 0, whatever the higher bytes hold.
static void lcd(uint32_t gsp, uint32_t word) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000B0040u; cmd[1] = word;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0);
  CHECK(cmd[0] == 0x000B0040u && cmd[1] == 0);
}

void test_main(void) {
  const uint32_t gsp = gsp_session();
  lcd(gsp, 0xC8804500u);   // flag 0 in the low byte with junk above it
  lcd(gsp, 0x5A5A5A01u);   // flag 1 in the low byte with junk above it
  PASS("gsp_lcd");
}
