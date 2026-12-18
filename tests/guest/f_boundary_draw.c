// frames: 6
#include "transfer_test.h"

// A synthetic program that draws on both screens in every frame, for the boundary
// (runtime/shared/boundary.h) and the app: tests/guest/run.sh runs it with --capture and
// --boundary at once and the 64-bit reader's images must equal pica-replay's of the capture; the
// app on the device runs it as its guest. Every word here is made up, nothing comes from the
// game.
// Per frame k, one command list (the register setup of tests/pica/make-capture.py's 'triangle')
// draws into the top screen's 240x400 colour buffer a background quad in a constant colour and a
// triangle in its vertices' colours, then into the bottom screen's 240x320 buffer a background
// quad and a narrower triangle, each in a constant colour; the three constants change with k, so
// every frame's images differ from the frame before. Then two DisplayTransfers copy the buffers
// to the linear heap, where the framebuffer info points. The vertices and indices are written
// once, in the linear heap, never flushed (the recorder finds them by comparing the heap).
// No floating point here (guest_test.h): the floats are their bit patterns.
#define LIN 0x30000000u                               // this title's LINEAR base (docs/titles/msr.md sections 4 and 8)
#define LIST ((volatile uint32_t*)LIN)                // the command list, up to 0x800 bytes
#define VERTS ((volatile uint32_t*)(LIN + 0x800))     // 10 vertices of 8 floats
#define INDEX ((volatile uint16_t*)(LIN + 0xA00))     // 12 indices
#define TOP_OUT (LIN + 0x10000)                       // 240x400 RGB8, 0x46500 bytes
#define BOTTOM_OUT (LIN + 0x60000)                    // 240x320 RGB8, 0x38400 bytes
#define FBINFO ((volatile uint32_t*)0x10000200u)      // client 0's top, then bottom (+0x40)
// VRAM by physical address in the registers, by its virtual one in the GX commands.
#define TOP_COLOUR 0x18000000u
#define BOTTOM_COLOUR 0x18100000u
#define TOP_DEPTH 0x18200000u
#define BOTTOM_DEPTH 0x18300000u
#define VIRT(p) ((p) - 0x18000000u + DT_VRAM)

#define F1 0x3F800000u     // 1.0
#define FM1 0xBF800000u    // -1.0
#define FH 0x3F000000u     // 0.5
#define FMH 0xBF000000u    // -0.5
#define F34 0x3F400000u    // 0.75
#define FM34 0xBF400000u   // -0.75
#define F78 0x3F600000u    // 0.875

static const uint32_t kVerts[10][8] = {
    // x, y, z, w, then r, g, b, a: the background quad (both screens)
    {FM1, FM1, FMH, F1, F1, F1, F1, F1}, {F1, FM1, FMH, F1, F1, F1, F1, F1},
    {FM1, F1, FMH, F1, F1, F1, F1, F1},  {F1, F1, FMH, F1, F1, F1, F1, F1},
    // the top screen's triangle: red, green, blue corners
    {FM34, FM34, FMH, F1, F1, 0, 0, F1}, {F34, FMH, FMH, F1, 0, F1, 0, F1},
    {0, F78, FMH, F1, 0, 0, F1, F1},
    // the bottom screen's triangle, drawn in a constant colour
    {FMH, F34, FMH, F1, F1, F1, F1, F1}, {FH, F34, FMH, F1, F1, F1, F1, F1},
    {0, FM34, FMH, F1, F1, F1, F1, F1},
};
static const uint16_t kIndex[12] = {0, 1, 2, 1, 3, 2, 4, 5, 6, 7, 8, 9};

static volatile uint32_t pairs;                       // PDC1 entries the reader took
static uint32_t done;
static uint64_t stack[256];
static uint32_t n;                                    // words in the list being built

static void reader(uint32_t arg) {                    // vb_reader, counting VBlank pairs
  (void)arg;
  for (;;) {
    vb_wait(vb_relay);
    while (VB_QUEUE[1] != 0) {
      const uint32_t i = VB_QUEUE[0];
      if (VB_QUEUE[0xC + i] == 3) pairs = pairs + 1;
      VB_QUEUE[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      VB_QUEUE[1] = (uint8_t)(VB_QUEUE[1] - 1);
    }
    struct Regs s = {{done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent
  }
}

static void put(uint32_t reg, uint32_t value) {       // one write, all four bytes (mask 0xF)
  LIST[n] = value;
  LIST[n + 1] = 0x000F0000u | reg;
  n += 2;
}

// The draw of indices [first, first + count) (the index list holds 16-bit indices, bit 31;
// its offset from the attribute base 0x18000000 is the linear heap's 0x08000A00).
static void draw(uint32_t first, uint32_t count) {
  put(0x228, count);
  put(0x227, 0x88000A00u + 2 * first);
  put(0x25F, 1); put(0x22F, 1); put(0x231, 1);
}

// One screen's buffers, viewport and draws; FRAMEBUFFER_FLUSH at the end, before the next.
static void target(uint32_t colour, uint32_t depth, uint32_t rows, uint32_t half_rows_f24,
                   uint32_t background, int top, uint32_t constant) {
  const uint32_t dim = 0x01000000u | (rows - 1) << 12 | 240;
  put(0x11E, dim); put(0x06E, dim);
  put(0x11D, colour >> 3); put(0x11C, depth >> 3);
  put(0x041, 0x45E000u); put(0x043, half_rows_f24);   // f24 120 and half the rows
  put(0x0C0, 0x0EEE0EEEu); put(0x0C3, background);    // stage 0: the constant
  draw(0, 6);
  if (top) {
    put(0x0C0, 0x0EE00EE0u);                          // stage 0: the primary colour
    draw(6, 3);
  } else {
    put(0x0C3, constant);
    draw(9, 3);
  }
  put(0x111, 1);
}

static void build_list(uint32_t k) {
  n = 0;
  put(0x117, 0x2); put(0x116, 0x3); put(0x11B, 0);
  put(0x112, 0xF); put(0x113, 0xF); put(0x114, 0); put(0x115, 0);
  put(0x25E, 0x306); put(0x229, 0x100); put(0x253, 0x100);
  put(0x200, 0x18000000u >> 3); put(0x201, 0xFF); put(0x202, 0x10000000u);
  put(0x242, 1); put(0x2B9, 0xA0000001u);
  put(0x203, 0x08000800u); put(0x204, 0x10); put(0x205, 0x20200000u); put(0x2BB, 0x10);
  put(0x04C, 0); put(0x06D, 1); put(0x107, 0x0F00);
  put(0x100, 0x00E40100u); put(0x101, 0x01010000u);
  put(0x2CB, 0); put(0x2CC, 0x4C000000u); put(0x2CC, 0x4C201000u); put(0x2CC, 0x88000000u);
  put(0x2D5, 0); put(0x2D6, 0x36F); put(0x2BA, 0x7FFF0000u); put(0x2B0, 0x7FFF0000u);
  put(0x04F, 2); put(0x050, 0x03020100u); put(0x051, 0x0B0A0908u); put(0x2BD, 3);
  put(0x0C8, 0x0FFF0FFFu); put(0x0D0, 0x0FFF0FFFu); put(0x0D8, 0x0FFF0FFFu);
  put(0x0F0, 0x0FFF0FFFu); put(0x0F8, 0x0FFF0FFFu);   // stages 1-5 pass the previous on
  target(TOP_COLOUR, TOP_DEPTH, 400, 0x469000u,       // f24 200
         0xFF000000u | (k * 0x25u & 0xFF) << 16 | (0x40 + k * 0x47u & 0xFF) << 8 | (0x80 + k * 0x13u & 0xFF),
         1, 0);
  target(BOTTOM_COLOUR, BOTTOM_DEPTH, 320, 0x464000u, // f24 160
         0xFF000000u | (0x30 + k * 0x11u & 0xFF) << 16 | (k * 0x3Bu & 0xFF) << 8 | (0x20 + k * 0x29u & 0xFF),
         0, 0xFF000000u | (0xC0 + k * 0x07u & 0xFF) << 16 | (0x10 + k * 0x5Du & 0xFF) << 8 | (k * 0x61u & 0xFF));
  put(0x010, 0x12345678u);                            // FINALIZE
}

static void entry(uint32_t i, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4,
                  uint32_t w5) {
  volatile uint32_t* e = GSP_ENTRY(i);
  e[0] = w0; e[1] = w1; e[2] = w2; e[3] = w3; e[4] = w4; e[5] = w5; e[6] = 0; e[7] = 0;
}

static void fbinfo(volatile uint32_t* b, uint32_t left) {  // entry 0, flag set; RGB8, stride 0x2D0
  b[0] = 0x100; b[1] = 0; b[2] = left; b[3] = left; b[4] = 0x2D0; b[5] = 0x101; b[6] = 0; b[7] = 0;
}

void test_main(void) {
  struct Regs l = {{0x10003, 0, 0, 0x100000, 3, 0}};  // ControlMemory: 1 MiB of linear memory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == LIN);
  dt_gsp = gsp_session();
  gsp_acquire(dt_gsp, 0, 0, 0xFFFF8001u);
  vb_relay = gsp_new_event();
  gsp_map(gsp_register(dt_gsp, 1, 0, vb_relay));
  done = gsp_new_event();
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread: it runs at once and waits
  CHECK(c.r[0] == 0);
  for (uint32_t v = 0; v < 10; ++v)
    for (uint32_t w = 0; w < 8; ++w) VERTS[8 * v + w] = kVerts[v][w];
  for (uint32_t i = 0; i < 12; ++i) INDEX[i] = kIndex[i];
  fbinfo(FBINFO, TOP_OUT);
  fbinfo(FBINFO + 0x10, BOTTOM_OUT);
  for (uint32_t k = 0;; ++k) {
    build_list(k);
    uint32_t i = GSP_QUEUE[0];                        // the queue is empty: start at its index
    entry(i, 0x01000101u, LIN, 4 * n, 0, 0, 0);       // ProcessCommandList
    i = i + 1 == 15 ? 0 : i + 1;
    entry(i, 0x01000103u, VIRT(TOP_COLOUR), TOP_OUT, DT_DIM(240, 400), DT_DIM(240, 400), 0x1000);
    i = i + 1 == 15 ? 0 : i + 1;
    entry(i, 0x01000103u, VIRT(BOTTOM_COLOUR), BOTTOM_OUT, DT_DIM(240, 320), DT_DIM(240, 320),
          0x1000);
    GSP_QUEUE[1] = 3;
    CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0 && GSP_QUEUE[1] == 0);
    if (k == 0) PASS("boundary_draw");
    while (pairs < k + 1) CHECK(vb_wait(done) == 0);
  }
}
