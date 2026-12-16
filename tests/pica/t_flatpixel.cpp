// GPUREG_FLAT_SHADING (0x058) and GPUREG_RASTER_PIXEL_MASK (0x060) select what the draws do
// not implement, so a write that enables them stops by name.
// 3dbrew GPU/Internal Registers: FLAT_SHADING bit 0 "0 = disabled, 1 = enabled", bit 8 "no
// known effect"; RASTER_PIXEL_MASK bit 0 "Unknown", bits 8-9 the mode, "0 All pixels".
#include "pica_test.h"

static pica::Status write(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  return g.submit(w, 2);
}

int main() {
  // Disabled, and the bits the page gives no effect, go on.
  {
    pica::Gpu g;
    CHECK(write(g, 0x058, 0).stop == pica::Stop::kNone);
    CHECK(write(g, 0x058, 0x100).stop == pica::Stop::kNone);   // bit 8: no known effect
    CHECK(write(g, 0x060, 0).stop == pica::Stop::kNone);
    CHECK(write(g, 0x060, 1).stop == pica::Stop::kNone);       // bit 0: unknown, mode 0
    CHECK(write(g, 0x060, 0x0C00).stop == pica::Stop::kNone);  // bits 10-11: not the mode
  }
  // Flat shading enabled stops by name, in the frame of the write, and nothing after it runs.
  {
    pica::Gpu g;
    g.begin_frame(4);
    const pica::Status s = write(g, 0x058, 1);
    CHECK(s.stop == pica::Stop::kRegister && s.id == 0x058 && s.frame == 4);
    CHECK(line_is(s, "pica: STOP FLAT_SHADING (0x058) frame 4"));
    CHECK(write(g, 0x041, 5).id == 0x058);  // stays stopped
  }
  {
    pica::Gpu g;
    CHECK(line_is(write(g, 0x058, 0x101), "pica: STOP FLAT_SHADING (0x058) frame 0"));
  }
  // A masked write that does not touch byte 0 leaves flat shading disabled; one that does stops.
  {
    pica::Gpu g;
    CHECK(write(g, 0x058, 1, 0xE).stop == pica::Stop::kNone);
    CHECK(write(g, 0x058, 1, 1).id == 0x058);
  }
  // Any raster pixel mask mode but 0 stops by name.
  for (uint32_t mode = 1; mode < 4; ++mode) {
    pica::Gpu g;
    g.begin_frame(9);
    const pica::Status s = write(g, 0x060, mode << 8 | 1);
    CHECK(s.stop == pica::Stop::kRegister && s.id == 0x060 && s.frame == 9);
    CHECK(line_is(s, "pica: STOP RASTER_PIXEL_MASK (0x060) frame 9"));
  }
  {
    pica::Gpu g;
    CHECK(write(g, 0x060, 0x200, 1).stop == pica::Stop::kNone);  // byte 1 not written
    CHECK(write(g, 0x060, 0x200, 2).id == 0x060);
  }
  return pass("flatpixel");
}
