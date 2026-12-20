// Savestates: the guest written at a frame boundary into a directory, and a new process started
// from it. state.cpp owns the file format and the table of modules; each module that stores
// something gives its part as one of the records below, with kernel objects as indices into the
// save's object list (handles.h: KObject::index).
#ifndef RUNTIME_HLE_STATE_H
#define RUNTIME_HLE_STATE_H

#include <stdint.h>

#include "../guest/guest.h"
#include "handles.h"

constexpr uint32_t kStateNone = 0xFFFFFFFFu;   // no object, in a record's object field

// --- the records (every field a little-endian word; padding is written as zero) -------------
struct StateRange {   // one of loader.cpp's ranges; contents: its pages are stored
  uint32_t addr, len, writable, contents;
};
struct StateObject {   // a KObject; owner: a mutex's owner (KObject::p) as an index
  uint32_t kind, refs, a, b, c, owner;
};
struct StateHandle {
  uint32_t slot, handle, object;
};
struct StateMemory {   // the commit total (loader.cpp), the linear heap's end (svc_memory.cpp)
  uint32_t commit, linear_next;
};
struct StateSched {   // threads.cpp's counters and clock; timeout: idle_vblank_rest's argument
  uint64_t ticks, seq, vblank_k, audio_k;
  uint32_t vblank_woken, audio_woken, frames, audio_frames, audio_on, woke_other, timeout, pad;
};
struct StateThread {   // one slot's GuestThread and its final GuestCpu
  uint32_t slot, object, priority;
  int32_t processor;
  uint64_t seq, wake_at;
  uint32_t ready, sleeping, timed, cont;
  uint32_t wait_count, wait[64], arbiter, address, mutexes;
  uint32_t entry, stack_top, arg, polling;   // polling: in a poll yield (0 in states before it)
  GuestCpu cpu;
};
struct StateGsp {   // ipc_gsp.cpp: rights, the relay event, the shared block
  uint32_t right, interrupt_event, shared;
};
struct StateApt {   // ipc_apt.cpp: its lock, Initialize's events, its flags and values
  uint32_t lock, notification, resume, enabled, parameter, parameter_command, notified,
      sleep_query, sleep_accepted, home_prepared, home_away;
  uint32_t cpu_time_set, cpu_time_limit;   // SetApplicationCpuTimeLimit's value
};
struct StateHid {   // ipc_hid.cpp: block, events, pad, counters, the script's cursors
  uint32_t shared, events[5], pad, cpad, entry_pad, pad_updates, accel_on, accel_updates;
  uint32_t script_lines, script_next, anchors, anchor_next, frame_now, touch_xy, touch_down, pad2;
  uint64_t script_hash;   // of the --input-script (ipc_hid.cpp script_hash); one record per anchor
  uint32_t gyro_on, gyro_entries;   // the gyroscope enabled, its ring entries so far
  int32_t gyro_turn[3], pad3;       // the frame's turn (yaw, pitch, roll)
  double gyro_residual[3];          // per ring word, the degrees not yet given (ipc_hid.cpp)
};
struct StateDsp {   // ipc_dsp.cpp: flags, the pipe's tail, its events, the volumes
  uint32_t loaded, memory, pipe_event, semaphore_event, pipe_left, pipe_written, signal_due, asleep;
  uint32_t reply, master_volume, master_volume_set, aux_volume[2], aux_on[2], pad;   // volumes: f32 bits
};
struct StateDspInput {   // one of the DSP's inputs (ipc_dsp.cpp), in fixed order
  uint32_t active, sync, rate, interpolation, polyphase, filter_enable, format, embedded_flags;
  uint8_t simple_filter[4], biquad_filter[12], coefficients[32];
  uint32_t gains[12];       // f32 bits
  uint32_t buffers[5][5];   // queue 0-3, then the one playing: address, samples, ADPCM data and
                            // its flags, id | pending << 16
  uint32_t has_buffer, position_lo, position_hi, buffer_id, buffer_id_dirty, decoded_lo, decoded_hi;
  int32_t history[9];       // cur, prev, hist1, hist2, simple_y1, biquad x1, x2, y1, y2
  uint32_t pad[3];
};
struct StateFs {   // ipc_fs.cpp: the archives' handles (0: none), the next handle, the priority
                   // SetPriority set (flag and value), and the archive-changed flag
  uint64_t archives[16], archive_next;
  uint32_t priority, priority_set, archive_changed, pad;
};
struct StateFsFile {   // ipc_fs.cpp: an open save file's session (an object index) and its name
  uint32_t object, pad;
  char name[256];      // "/" and the name, NUL-terminated
};
struct StateY2r {   // ipc_y2r.cpp: DriverInitialize answered, DriverFinalize not yet
  uint32_t driver;
};
struct StateY2rTransfer {   // ipc_y2r.cpp: a SetSending*/SetReceiving buffer; all 0xFFFFFFFF unset
  uint32_t addr, size, unit, gap;
};
// ipc_y2r.cpp: the conversion's settings as the Set* commands left them; 0xFFFFFFFF (kStateNone)
// in a field none has set yet.
struct StateY2rSettings {
  uint32_t input_format, output_format, rotation, block_alignment, line_width, lines, coefficient,
      alpha;
  StateY2rTransfer y, u, v, out;
};
struct StateY2rConv {   // ipc_y2r.cpp: SetTransferEndInterrupt's flag, the transfer-end event
  uint32_t end_interrupt, end_event;   // end_event: an object index or kStateNone
  StateY2rSettings settings;
};
struct StateGx {   // ipc_hid.cpp: the --gx-hash fingerprint
  uint64_t hash;
  uint32_t lists, pad;
};
struct StateCapture {   // capture.cpp, while frame records were built: the frame, the shadow's size
  uint32_t frame, shadow_size;
};
struct StateNet {   // runtime/guest/trap.cpp: the unpatched svc sites the seccomp net reported
  uint32_t count, sites[64];
};

// --- helpers for the modules ---------------------------------------------------------------
inline uint32_t state_index(const KObject* o) { return o != nullptr ? o->index : kStateNone; }
inline KObject* state_object(uint32_t index, KObject* const* objects) {
  return index == kStateNone ? nullptr : objects[index];
}
// kStateNone, or an index of the record's object list that names an object of that kind.
inline bool state_index_ok(uint32_t index, const StateObject* objects, uint32_t n, ObjKind kind) {
  return index == kStateNone || (index < n && objects[index].kind == uint32_t(kind));
}
// Whether [addr, addr + len) lies inside one of a state's ranges (writable: one stored
// writable): guest_range_ok and guest_range_writable against the ranges of the state a load
// checks, before they are this process's.
inline bool state_range_ok(const StateRange* r, uint32_t n, uint32_t addr, uint32_t len, bool writable) {
  for (uint32_t i = 0; i < n; ++i)
    if ((r[i].writable != 0 || !writable) && addr >= r[i].addr && len <= r[i].len &&
        addr - r[i].addr <= r[i].len - len)
      return true;
  return false;
}
// Whether [addr, addr + len) lies inside the application heap (0x08000000-0x10000000) or the
// linear heap's reservation (0x30000000-0x38000000, docs/titles/msr.md sections 4 and 8;
// 3dbrew "Memory layout"). A transfer or arbiter address stored before its range was freed is
// still one a run could have stored while it remains in the reservation.
inline bool state_reservation_ok(uint32_t addr, uint32_t len) {
  constexpr uint32_t kHeapBase = 0x08000000, kHeapEnd = 0x10000000;
  constexpr uint32_t kLinearBase = 0x30000000, kLinearEnd = 0x38000000;
  return (addr >= kHeapBase && addr <= kHeapEnd && len <= kHeapEnd - addr) ||
         (addr >= kLinearBase && addr <= kLinearEnd && len <= kLinearEnd - addr);
}
// The image's executable segment (guest.h Image::exec_addr, exec_size), as a load checks against.
struct StateExec {
  uint32_t addr, size;
};

// --- main.cpp --------------------------------------------------------------------------------
// --state-save-at <frame> <dir>: write the state into dir at that VBlank pair, and run on.
bool state_save_set(const char* frame, const char* dir, const char** why);
bool state_save_wanted();
// --state-saves live|copy (with --state-load): live leaves --save-dir's save files as they are;
// copy (the default) brings the state's into an empty one.
bool state_saves_set(const char* mode, const char** why);
// FNV-1a 64 of the image as it is now: its entry, then each guest range below the stub area (its
// segments) by address, length and bytes. Taken before apply_patches, it is the decoded image's
// identity, the key of runtime/guest/title.cpp's table; state_image_set takes it after.
uint64_t state_image_hash(const Image& image);
// After protect_image(), before the game starts, when either switch is given: the image's hash.
void state_image_set(const Image& image);
// --state-load <dir>: replace the process by the state. false: why (nothing of the guest ran).
// frames: --capture or --boundary is given, so the state must hold the frame records' part
// (CAPTURE, SHADOW), which then becomes capture.cpp's before capture_set/capture_boundary_set.
bool state_load(const char* dir, bool frames, const char** why);
[[noreturn]] void state_run_loaded();   // then: every thread goes on where the state left it

// --- threads.cpp -----------------------------------------------------------------------------
// The save point: idle_vblank, under the scheduler's lock, right after a VBlank pair counted
// frame `frame` (capture_frame), before the frame's input. Writes the state or refuses by name.
void state_at_frame(uint32_t frame, bool timeout);
const char* threads_state_refusal();   // a thread the state cannot hold, or nullptr
void threads_state_account();          // object_account for every reference the scheduler holds
uint32_t threads_state_save(StateSched* sched, StateThread* threads, bool timeout);   // slots in use
const char* threads_state_check(const StateThread* threads, uint32_t n, const StateObject* objects,
                                uint32_t objects_n, const StateRange* ranges, uint32_t ranges_n,
                                StateExec exec);
void threads_state_load(const StateSched& sched, const StateThread* threads, uint32_t n,
                        KObject* const* objects);
[[noreturn]] void threads_state_resume(uint32_t main_entry);

// --- the modules -----------------------------------------------------------------------------
uint32_t memory_state_ranges(StateRange* out);                      // state_memory.cpp
const char* memory_state_check(const StateRange* r, uint32_t n);
const char* memory_state_map(const StateRange* r, uint32_t n);
const char* memory_state_seal(const StateRange* r, uint32_t n, uint32_t commit);
void linear_heap_end_set(uint32_t end);                             // svc_memory.cpp
// The linear heap's end, every memory block's size and mapping, and every range this process
// lacks, against what ControlMemory and MapMemoryBlock could have made.
// service: a range a service maps itself (DSP memory) that the state may hold, or len 0.
const char* memory_state_made_check(const StateRange* r, uint32_t n, const StateObject* objects,
                                    uint32_t objects_n, uint32_t linear_next, StateRange service);
void gsp_state_account();                                           // ipc_gsp.cpp
const char* gsp_state_refusal();   // completions pending: never at a pair
void gsp_state_save(StateGsp* s);
const char* gsp_state_check(const StateGsp& s, const StateObject* objects, uint32_t n);
void gsp_state_load(const StateGsp& s, KObject* const* objects);
void apt_state_account();                                           // ipc_apt.cpp
void apt_state_save(StateApt* s);
const char* apt_state_check(const StateApt& s, const StateObject* objects, uint32_t n);
void apt_state_load(const StateApt& s, KObject* const* objects);
void hid_state_account();
uint32_t hid_state_anchors();   // this run's --input-script anchors (a state's anchor count)
uint32_t hid_state_save(StateHid* s, uint32_t* anchor_frames);   // the anchors' frames: n
const char* hid_state_check(const StateHid& s, const uint32_t* anchor_frames, const StateObject* objects,
                            uint32_t n, uint32_t frames);
void hid_state_load(const StateHid& s, const uint32_t* anchor_frames, KObject* const* objects);
void hid_gx_state_save(StateGx* s);
void hid_gx_state_load(const StateGx& s);
void dsp_state_account();                                           // ipc_dsp.cpp
void dsp_state_save(StateDsp* s, StateDspInput* inputs);
const char* dsp_state_check(const StateDsp& s, const StateDspInput* inputs, const StateObject* objects,
                            uint32_t n);
void dsp_state_load(const StateDsp& s, const StateDspInput* inputs, KObject* const* objects);
bool dsp_state_memory(const StateDsp& s, uint32_t* addr, uint32_t* len);   // mapped: DSP memory
// state.cpp's host file steps, shared with the save archive's commit (ipc_fs.cpp): one file
// copied anew and fsynced (false: errno says why); a directory fsynced; every file and one
// directory level of files unlinked, then the directory removed.
bool state_copy_file(const char* from, const char* to);
bool state_sync_dir(const char* dir);
void state_remove_files(const char* dir);
const char* fs_save_dir();                                          // ipc_fs.cpp: --save-dir
const char* fs_savedata_dir();
bool fs_save_name_ok(const char* name);   // "/" path OpenFile admits, one directory level at most
void fs_state_save(StateFs* s);
uint32_t fs_state_files(StateFsFile* out, uint32_t max);   // the open save files (indices numbered)
const char* fs_state_check(const StateFs& s, const StateFsFile* files, uint32_t files_n,
                           const StateObject* objects, uint32_t n);
// After the save files are in --save-dir: every open one reopened with its flags.
const char* fs_state_load(const StateFs& s, const StateFsFile* files, uint32_t files_n,
                          KObject* const* objects, uint32_t n);
void y2r_state_account();                                           // ipc_y2r.cpp
void y2r_state_save(StateY2r* s, StateY2rConv* e);
const char* y2r_state_check(const StateY2r& s, const StateY2rConv& e, const StateObject* objects,
                            uint32_t n, const StateRange* ranges, uint32_t ranges_n);
void y2r_state_load(const StateY2r& s, const StateY2rConv& e, KObject* const* objects);
bool capture_measure_on();                                          // capture.cpp
void capture_measure_save(uint64_t ns);   // a save step's wall time (ipc_fs.cpp), for STALL
bool capture_state_on();
uint32_t capture_state_frame();
uint32_t capture_shadow_size();
const char* capture_state_refusal();
const uint8_t* capture_shadow_page(uint32_t offset);
bool capture_state_load(uint32_t frame, uint32_t size);
uint8_t* capture_shadow_at(uint32_t offset);
// --boundary's savestate words (runtime/shared/boundary.h, "Savestates"): whether the boundary is
// on; the app's newest request not taken yet (its kind, 0 none; its directory into `dir`,
// boundary::kStatePathBytes); the answer to it; the ask for the renderer's part of the state of
// `frame` in `dir` (true: the app wrote renderer.bin; the app's stop or its death end the run);
// the end of this guest for a load of `dir` (exit 7).
bool capture_boundary_on();
uint32_t capture_boundary_state_request(char* dir);
void capture_boundary_state_answer(uint32_t result);
bool capture_boundary_ask_renderer(uint32_t frame, const char* dir);
[[noreturn]] void capture_boundary_load_end(const char* dir);
uint32_t svc_net_inside();                                          // runtime/guest/trap.cpp
uint32_t svc_net_sites(uint32_t* out);   // the sites reported (out: 64), their count
void svc_net_sites_set(const uint32_t* sites, uint32_t n);
extern "C" [[noreturn]] void guest_resume(uint32_t entry);          // runtime/guest/entry.s

#endif  // RUNTIME_HLE_STATE_H
