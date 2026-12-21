#include "dma_test.h"
#include "save_test.h"
#include "state_test.h"

// Savestates: the services whose state a save stores and that no other program holds across a
// VBlank pair. Alone an ordinary t_ test; tests/guest/state.sh and state_live.sh save it at
// frame 3 and load the state in a new process (state.sh with an empty --save-dir, state_live.sh
// with live and copy save directories).
//   gsp::Gpu  a RequestDMA into VRAM at every frame: VRAM's bytes are in the state
//   fs:USER   SetPriority(0) before the first frame, GetPriority at frame 5 (the priority is in
//             the state), the save archive open, /st.bin open for writing across the frames (a
//             load reopens it by its name, in the save files the state brought), 4 bytes
//             written at each frame; the RomFS image open, 16 bytes read at each frame; an
//             OpenDirectory session closed but its handle kept open across the frames (the
//             state holds the closed FSDir session); at the end /st.bin closed, the archive
//             committed (ControlArchive) and /st.bin read back
//   y2r:u     the driver initialized; finalized at frame 3, initialized again at frame 5 and
//             finalized at frame 7 (either one twice in a row stops: the flag is in the state);
//             the transfer-end event asked for at the start and at frame 6: SignalEvent through
//             the second handle must be seen through the first (y2r's own reference is in the
//             state: a load that lost it would make a new event); the conversion's settings
//             sent once at the start (an 8x8 picture), a StartConversion at every frame of
//             a picture that changes with the frame: its bytes and the event's state are
//             printed (a load that lost a setting stops at StartConversion). Before frame 1
//             SetSendingY names a heap page and SetReceiving a linear page, both freed before
//             the save: the frame-1 state must load with transfers in the reservations, and the
//             first frame sets both back to the static picture buffers before converting.
static uint8_t path[32], buf[0x40];
static uint32_t fs, archive, file, romfile, y2r, path_bytes;
static const uint32_t zeros[3] = {0, 0, 0};
static const uint8_t empty[1] = {0};

static uint32_t wait_relay(void) {                    // WaitSynchronizationN, 10 s
  uint32_t h = vb_relay;
  struct Regs w = {{10000000000ull & 0xFFFFFFFFu, (uint32_t)&h, 1, 0, 10000000000ull >> 32, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
static uint32_t y2r_send(uint32_t header) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header;
  sv_send(y2r);
  return cmd[1];
}
static uint32_t y2r_send1(uint32_t header, uint32_t word) {
  t_cmd()[1] = word;
  return y2r_send(header);
}
static uint8_t cv_y[64], cv_u[16], cv_v[16], cv_out[8 * 8 * 3];
static uint32_t y2r_transfer(uint32_t header, const void* addr, uint32_t size, uint32_t unit) {
  uint32_t* cmd = t_cmd();
  cmd[1] = (uint32_t)addr; cmd[2] = size; cmd[3] = unit; cmd[4] = 0; cmd[5] = 0;
  cmd[6] = 0xFFFF8001u;
  return y2r_send(header);
}
static void file_rw(uint32_t f, uint32_t command, uint32_t at, uint32_t size, void* p) {
  uint32_t* cmd = t_cmd();                            // Read (0x080200C2) or Write (0x08030102)
  cmd[0] = command; cmd[1] = at; cmd[2] = 0; cmd[3] = size;
  if (command == 0x08030102u) {
    cmd[4] = 0x101; cmd[5] = (size << 4) | 0xA; cmd[6] = (uint32_t)p;
  } else {
    cmd[4] = (size << 4) | 0xC; cmd[5] = (uint32_t)p;
  }
  sv_send(f);
  CHECK(cmd[0] == (command & 0xFFFF0000u) + 0x80u && cmd[1] == 0 && cmd[2] == size);
}
static uint32_t control_memory(uint32_t op, uint32_t addr, uint32_t size, uint32_t perm,
                                uint32_t* where) {
  struct Regs m = {{op, addr, 0, size, perm, 0}};
  svc_call(0x01, &m);
  *where = m.r[1];
  return m.r[0];
}
static uint32_t open_save(uint32_t flags) {
  sv_open_file(fs, archive, flags, 4, path, path_bytes);
  CHECK(t_cmd()[0] == 0x08020042u && t_cmd()[1] == 0 && t_cmd()[3] != 0);
  return t_cmd()[3];
}
static uint32_t open_romfs(void) {                    // OpenFileDirectly, as t_fs_romfs.c
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u; cmd[1] = 0; cmd[2] = 3; cmd[3] = 1; cmd[4] = 1; cmd[5] = 2; cmd[6] = 12;
  cmd[7] = 1; cmd[8] = 0; cmd[9] = (1u << 14) | 0x802; cmd[10] = (uint32_t)empty;
  cmd[11] = (12u << 14) | 2; cmd[12] = (uint32_t)zeros;
  sv_send(fs);
  CHECK(cmd[1] == 0 && cmd[3] != 0);
  return cmd[3];
}
static uint32_t vram_sum(void) {
  uint32_t s = 0;
  for (uint32_t i = 0; i < 0x2400; ++i) s = s * 31u + ((volatile uint32_t*)DT_VRAM)[i];
  return s;
}

void test_main(void) {
  dt_setup(1);                                        // linear memory, rights, relay, block
  volatile uint8_t* mem = (volatile uint8_t*)DT_LINEAR;
  for (uint32_t i = 0; i < 0x2000; ++i) mem[i] = (uint8_t)(i * 13 + 5);
  path_bytes = sv_utf16(path, 0, "/st.bin");
  fs = sv_session();
  uint32_t* prio = t_cmd();
  prio[0] = 0x08620040u; prio[1] = 0;                 // SetPriority(0), kept by the state
  sv_send(fs);
  CHECK(prio[0] == 0x08620040u && prio[1] == 0);
  archive = sv_save_archive(fs);
  static uint8_t sav_dir[32], sav_file[32];
  const uint32_t sav_dir_bytes = sv_utf16(sav_dir, 0, "/sav/");
  const uint32_t sav_file_bytes = sv_utf16(sav_file, 0, "/sav/in.bin");
  sv_create_dir(fs, archive, 0, 4, sav_dir, sav_dir_bytes);
  CHECK(t_cmd()[0] == 0x08090040u && t_cmd()[1] == 0);
  sv_open_file(fs, archive, 6, 4, sav_file, sav_file_bytes);
  CHECK(t_cmd()[0] == 0x08020042u && t_cmd()[1] == 0 && t_cmd()[3] != 0);
  const uint32_t inner = t_cmd()[3];
  t_cmd()[0] = 0x08050080u; t_cmd()[1] = 4; t_cmd()[2] = 0;   // SetSize
  sv_send(inner);
  CHECK(t_cmd()[0] == 0x08050040u && t_cmd()[1] == 0);
  static const uint32_t inner_word = 0x11223344;
  t_cmd()[0] = 0x08030102u; t_cmd()[1] = 0; t_cmd()[2] = 0; t_cmd()[3] = 4;
  t_cmd()[4] = 0x101; t_cmd()[5] = 0x4A; t_cmd()[6] = (uint32_t)&inner_word;
  sv_send(inner);
  CHECK(t_cmd()[0] == 0x08030080u && t_cmd()[1] == 0 && t_cmd()[2] == 4);
  t_cmd()[0] = 0x08080000u;                           // Close
  sv_send(inner);
  CHECK(t_cmd()[0] == 0x08080040u && t_cmd()[1] == 0);
  struct Regs ih = {{inner, 0, 0, 0, 0, 0}};
  svc_call(0x23, &ih);                                // CloseHandle
  CHECK(ih.r[0] == 0);
  file = open_save(6);                                // Write|Create: made, empty
  t_cmd()[0] = 0x08050080u; t_cmd()[1] = 0x40; t_cmd()[2] = 0;   // SetSize
  sv_send(file);
  CHECK(t_cmd()[1] == 0);
  romfile = open_romfs();
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A723279u; cmd[2] = 0x00000075u; cmd[3] = 5; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);                                 // GetServiceHandle("y2r:u")
  CHECK(r.r[0] == 0 && cmd[1] == 0);
  y2r = cmd[3];
  CHECK(y2r_send(0x002B0000u) == 0);                  // DriverInitialize
  cmd = t_cmd();
  cmd[0] = 0x000D0040u; cmd[1] = 1;                   // SetTransferEndInterrupt(enable)
  sv_send(y2r);
  CHECK(cmd[1] == 0);
  CHECK(y2r_send(0x000F0000u) == 0);                  // GetTransferEndEvent
  const uint32_t end1 = t_cmd()[3];
  static const uint32_t settings[][2] = {
      {0x00010040u, 1}, {0x00030040u, 1}, {0x00050040u, 0}, {0x00070040u, 1},
      {0x001A0040u, 8}, {0x001C0040u, 8}, {0x00200040u, 2}, {0x00220040u, 0xFF}};
  for (uint32_t i = 0; i < 8; ++i) CHECK(y2r_send1(settings[i][0], settings[i][1]) == 0);
  uint32_t at = 0, lin = 0, freed = 0;
  CHECK(control_memory(3, 0x08000000u, 0x1000, 3, &at) == 0 && at == 0x08000000u);
  CHECK(y2r_transfer(0x00100102u, (const void*)at, 64, 8) == 0);   // SetSendingY in the heap
  CHECK(control_memory(0x10003u, 0, 0x1000, 3, &lin) == 0 && lin == 0x30002000u);
  CHECK(y2r_transfer(0x00180102u, (const void*)lin, 192, 192) == 0);   // SetReceiving in linear
  CHECK(control_memory(1, at, 0x1000, 0, &freed) == 0);
  CHECK(control_memory(1, lin, 0x1000, 0, &freed) == 0);
  CHECK(y2r_transfer(0x00110102u, cv_u, 16, 4) == 0);   // SetSendingU
  CHECK(y2r_transfer(0x00120102u, cv_v, 16, 4) == 0);   // SetSendingV
  static uint8_t root[4] = {'/', 0, 0, 0};
  sv_open_dir(fs, archive, 4, root, 4);               // a directory session, closed below
  CHECK(t_cmd()[0] == 0x080b0042u && t_cmd()[1] == 0 && t_cmd()[3] != 0);
  const uint32_t dir = t_cmd()[3];
  sv_dir_close(dir);
  CHECK(t_cmd()[0] == 0x08020040u && t_cmd()[1] == 0);
  st_report("start", vram_sum(), archive, 0);
  uint32_t frame = 0;
  while (frame < 8) {
    CHECK(wait_relay() == 0);
    const uint32_t pairs = st_drain();
    if (pairs == 0) continue;                         // a RequestDMA's completion
    frame += pairs;
    dma_entry(GSP_QUEUE[0], DT_LINEAR + 0x40 * frame, DT_VRAM + 0x1000 * frame + 4 * frame, 0x40, 0);
    GSP_QUEUE[1] = 1;
    CHECK(gsp_trigger(dt_gsp) == 0);
    uint32_t word = frame * 0x01010101u;
    file_rw(file, 0x08030102u, 4 * frame, 4, &word);
    file_rw(romfile, 0x080200C2u, 16 * frame, 16, buf);
    if (frame == 5) {                                 // the priority survives save and load
      cmd = t_cmd();
      cmd[0] = 0x08630000u;                           // GetPriority
      sv_send(fs);
      CHECK(cmd[0] == 0x08630080u && cmd[1] == 0 && cmd[2] == 0);
      st_report("fs priority", cmd[2], 0, 0);
    }
    uint32_t rs = 0;
    for (uint32_t i = 0; i < 16; ++i) rs = rs * 31u + buf[i];
    if (frame == 1) {                                 // the freed transfers become valid buffers
      CHECK(y2r_transfer(0x00100102u, cv_y, 64, 8) == 0);
      CHECK(y2r_transfer(0x00180102u, cv_out, 192, 192) == 0);
    }
    if (frame == 3 || frame == 7) CHECK(y2r_send(0x002C0000u) == 0);   // DriverFinalize
    if (frame == 5) CHECK(y2r_send(0x002B0000u) == 0);                 // DriverInitialize
    if (frame == 6) {
      CHECK(y2r_send(0x000F0000u) == 0);              // GetTransferEndEvent again
      struct Regs sig = {{t_cmd()[3], 0, 0, 0, 0, 0}};
      svc_call(0x18, &sig);                           // SignalEvent through the new handle
      uint32_t h = end1;
      struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};
      svc_call(0x25, &w);                             // seen through the first one
      st_report("y2r event", sig.r[0], w.r[0], 0);
      CHECK(sig.r[0] == 0 && w.r[0] == 0);
    }
    for (uint32_t i = 0; i < 64; ++i) cv_y[i] = (uint8_t)(16 + 3 * i + 7 * frame);
    for (uint32_t i = 0; i < 16; ++i) cv_u[i] = cv_v[15 - i] = (uint8_t)(100 + 4 * i + frame);
    struct Regs clr = {{end1, 0, 0, 0, 0, 0}};
    svc_call(0x19, &clr);                             // ClearEvent, as the game does
    CHECK(y2r_send(0x00260000u) == 0);                // StartConversion
    uint32_t h = end1, cs = 0;
    struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};
    svc_call(0x25, &w);                               // signalled by the conversion
    for (uint32_t i = 0; i < sizeof cv_out; ++i) cs = cs * 31u + cv_out[i];
    st_report("y2r conversion", cs, w.r[0], 0);
    st_report("frame", frame, vram_sum(), rs);
  }
  cmd = t_cmd();
  cmd[0] = 0x08080000u;                               // Close the written file
  sv_send(file);
  CHECK(cmd[1] == 0);
  static volatile uint8_t in = 0, out = 0;           // ControlArchive: commit
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);
  CHECK(cmd[1] == 0);
  const uint32_t back = open_save(1);
  file_rw(back, 0x080200C2u, 0, 4 * (frame + 1), buf);
  uint32_t same = 1;
  for (uint32_t f = 1; f <= frame; ++f) {
    uint32_t w;
    __builtin_memcpy(&w, buf + 4 * f, 4);
    same &= w == f * 0x01010101u;
  }
  st_report("read back", same, frame, 0);
  CHECK(same);
  PASS("state_services");
  t_exit();
}
