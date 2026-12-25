// Replays a capture recording through runtime/pica. The recording format (PICACAP/PICAIDX
// version 1, frame records "FRAM") is described by replay.cpp and tests/capture-check.py.
#pragma once

#include <stdint.h>

#include "once_counts.h"

// The screens to write: at the end of frame `frame`, the top screen's image to `path[0]` and the
// bottom's to `path[1]` (PNG), as GSP last loaded them from the framebuffer info, turned the way
// the 3DS held normally shows them (400x240 top, 320x240 bottom), each with the line
// "pica-replay: wrote <path> <rows>x240".
struct Shot {
  uint32_t frame;
  const char* path[2];
};

// Replays the recording in directory `dir`, frame by frame, and prints its result:
//   "pica-replay: memory VRAM crc32 <8 hex> linear heap crc32 <8 hex>", the image of VRAM and the
//   linear heap rebuilt from the MEMORY records at the end of the replay, then the last line:
//   "pica: END after <n> frames" (exit 0), n the number of frame records; or the STOP line of the
//   first thing the replay has no implementation for (exit 3): a register (pica::format_stop), a
//   GX command ("pica: STOP GX DisplayTransfer frame 2"), or memory it cannot place.
// A recording that breaks the capture format ends with "pica-replay: FAIL <what>" (exit 2), and
// so does a `shot` (or nullptr) for a frame the recording does not have or that has no screen
// loaded yet.
int replay(const char* dir, const Shot* shot);

// The same replay fed one frame record at a time by a caller (a boundary reader), each frame as
// it arrives in a slot of the frame queue (runtime/shared/boundary.h). The GLES 3.2 context is
// the caller's, current on the calling thread for every call here (on the host headless::open, on
// the device the app's window context); the session creates no context of its own.
struct Session;
// A session with VRAM and the linear heap at zero; nullptr when out of memory.
Session* session_open();
// Replays frame record k, `size` bytes at `frame` (a "FRAM" record: header, records, FBINFO
// last), with the checks replay() makes; the frames must come 0, 1, 2, ... With `shot` naming
// frame k the two screens are written as replay() writes them. Returns 0, or 3 for a STOP and 2
// for a FAIL, whose line session_line() returns ("pica: STOP ..." as replay() prints it, or the
// FAIL's text); after either, every later call returns 2.
int session_frame(Session* session, const uint8_t* frame, uint32_t size, uint32_t k,
                  const Shot* shot);
// Writes the two screens at the end of frame shot->frame, the frame session_frame() replayed
// last, as replay() writes them; false (the reason in session_line()) when it is not that frame
// or a screen is not loaded.
bool session_shot(Session* session, const Shot* shot);
const char* session_line(const Session* session);
// Draw-once's plans (#262) are made on a thread of their own from now on (#272); before the
// first frame.
void session_plan_thread(Session* session);
// That thread runs on the CPUs of `cpus` (bit n: CPU n, not 0) from its next record on: the app
// keeps it off the render thread's core (#302).
void session_plan_cpus(Session* session, uint32_t cpus);
// Frame record k, which session_frame() will be given later: its plan is made meanwhile. Call
// in order, each record as soon as it is there; one too many ahead is ignored. The bytes must
// stay as they are until session_frame() of frame k has returned, or session_close().
void session_plan_ahead(Session* session, const uint8_t* frame, uint32_t size, uint32_t k);
// From now on fn(ctx) is called on session_frame()'s thread before each record and each draw it
// makes (#302), so that a caller can give session_plan_ahead() a record as soon as it is there.
// fn may call session_plan_ahead() for later frames and nothing else of the session. nullptr:
// no calls.
void session_poll(Session* session, void (*fn)(void* ctx), void* ctx);
// Screen 0 (top) or 1 (bottom) as GSP last loaded it: *rows rows (400, 320) of 240 pixels of the
// bytes B, G, R (the framebuffer info's RGB8, stride 0x2D0), or nullptr while no DisplayTransfer
// has loaded it (or when GL fails writing it to memory, the reason in session_line()). Valid
// until the next session_frame().
const uint8_t* session_screen(Session* session, int screen, uint32_t* rows);
// The same screen as a GL texture of the session's context (Targets::screen_texture):
// 240 x *rows texels, texel (p, r) pixel p of row r, its R, G, B in r, g, b; the texture a
// DisplayTransfer in GL wrote, so that it is presented without a read-back, else one loaded from
// memory. 0 while no DisplayTransfer has loaded it, or when GL fails (session_line()). Valid
// until the next call here. The texture's own size goes to *gl_w x *gl_h (each may be nullptr):
// 240 x *rows at 1x, the panel's scale with targets::native_screens on (Targets::screen_texture).
uint32_t session_screen_texture(Session* session, int screen, uint32_t* rows,
                                uint32_t* gl_w = nullptr, uint32_t* gl_h = nullptr);
// Whether a DisplayTransfer has loaded screen 0 or 1 (nothing is synced or read).
bool session_screen_loaded(const Session* session, int screen);
// How many times, since the session opened, what the screens show may have changed:
// a DisplayTransfer's framebuffer info loaded the screens, or a MEMORY record wrote into a
// loaded screen's framebuffer. Equal before and after a frame: its screens are the ones before
// it. A draw into a screen's framebuffer is not counted: only memory writes and load_screens()
// count.
uint32_t session_screen_changes(const Session* session);
// The same for screen 0 (top) or 1 (bottom) alone: how many times what it shows may have changed
// - a framebuffer info loaded it from another framebuffer than before (or the first time), or a
// DisplayTransfer's output or a MEMORY record wrote into the framebuffer it shows. Equal at two
// presents: the screen shows the same picture at both. Draws do not count, as above.
uint32_t session_screen_changes_of(const Session* session, int screen);
// What draw-once (once.h, #262; pipeline.h kLeverBothEyes) did in this session's frames.
const once::Counts& session_once_counts(const Session* session);
void session_close(Session* session);

// The player's mode, which a caller turns on; every host tool keeps the hard STOP. From this call
// on, a draw of `session` that would stop - a GPUREG_DRAWELEMENTS write of the game's form whose
// register, vertex shader or renderer case has no implementation (rc 3, the line the replay would
// end with) - is left out and the frame goes on: the draw changes no pixel, the register file
// keeps what was written. Every other STOP (a register write that is not a draw, a list, a GX
// command, a MEMORY record) and every FAIL, a GL failure in a draw included, ends the replay as
// before.
void session_leave_out_draws(Session* session);
// The kinds of draw left out so far: a kind is a STOP line without its " frame <n>". Kind i's
// line (i < session_left_out_kinds()) is the STOP line of its first draw left out, frame
// included, as the replay would have ended with it; nullptr past them. At most 32 kinds are
// kept; draws of a later kind are left out and counted in session_left_out_draws() alone.
uint32_t session_left_out_kinds(const Session* session);
const char* session_left_out_line(const Session* session, uint32_t i);
uint64_t session_left_out_draws(const Session* session);
// The test hook for the player's mode: the first draw replayed in frame `frame` or later stops
// as one the renderer has no implementation for, with the line "pica: STOP DRAWELEMENTS (0x22F)
// forced by the test hook pica_stop_frame frame <n>" - left out under session_leave_out_draws(),
// ending the replay (rc 3) otherwise. Once.
void session_force_draw_stop(Session* session, uint32_t frame);

// The renderer's part of a savestate, at the end of the frame session_frame() replayed last: the
// processor's state (pica::Gpu), which screens are shown from where, and VRAM and the linear heap
// as the replay has them, after everything GL holds of them was written back (Targets::finish).
// Written to `path` (made anew through `path`.tmp and a rename). False, the reason in
// session_line() and nothing written, when GL holds what memory does not (draws not flushed,
// alpha left unknown), or the file cannot be written; the session goes on either way.
bool session_save(Session* session, const char* path);
// A session from a file session_save() wrote: the next frame it takes is the one after those
// replayed before the save, in *frame. nullptr, the reason in session_line(), when the file is
// not one this build wrote or is malformed.
Session* session_open_state(const char* path, uint32_t* frame);
// The frame record session_frame() takes next.
uint32_t session_next(const Session* session);

// Turns a screen's framebuffer as session_screen() returns it (`rows` rows of 240 pixels B, G, R)
// into the image the 3DS held normally shows: `rows` x 240 pixels, rows top first, 4 bytes
// R, G, B, A per pixel, written to `rgba` (rows * 240 * 4 bytes). The PNGs of replay() and
// session_shot() are these images.
void screen_shown(const uint8_t* framebuffer, uint32_t rows, uint8_t* rgba);
