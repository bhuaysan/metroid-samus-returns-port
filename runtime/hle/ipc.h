// Services: sessions, and the request buffer in the thread-local block.
#ifndef RUNTIME_HLE_IPC_H
#define RUNTIME_HLE_IPC_H

#include <stdint.h>

// Which service a session talks to. Stored in KObject::a of a session object. kServiceFsFile
// is a file that fs:USER opened, kServiceFsDir a directory it opened.
enum ServiceId : uint32_t {
  kServiceSrv = 1,
  kServiceAptU = 2,
  kServiceFsUser = 3,
  kServiceFsFile = 4,
  kServiceGsp = 5,
  kServiceDsp = 6,
  kServiceCfg = 7,
  kServiceHid = 8,
  kServiceNdm = 9,
  kServiceY2r = 10,
  kServiceErrF = 11,   // the port err:f, reached by ConnectToPort (ipc_err.cpp)
  kServiceFsDir = 12,
  kServiceNfc = 13,
  kServiceLimit,  // One past the last service. Keep the saved ids consecutive.
};

// VRAM, mapped read-only under the ASSUMPTION in ipc_gsp.cpp; only GSP writes it (ipc_gsp.cpp
// gsp_vram_map, RequestDMA). 3dbrew "Memory layout"
// (https://www.3dbrew.org/wiki/Memory_layout): 0x1F000000, 0x600000 bytes.
constexpr uint32_t kVram = 0x1F000000, kVramSize = 0x600000;

constexpr uint32_t ipc_header(uint32_t command, uint32_t normal, uint32_t translate) {
  return (command << 16) | (normal << 6) | translate;
}

const char* service_name(uint32_t id);     // "srv:", "APT:A", ... for messages
void srv_request(uint32_t* cmd);           // the service manager; ipc_srv.cpp
void apt_request(uint32_t* cmd);           // the applet manager APT:A; ipc_apt.cpp
void fs_request(uint32_t* cmd);            // the file system fs:USER; ipc_fs.cpp
void gsp_request(uint32_t* cmd);           // the graphics service gsp::Gpu; ipc_gsp.cpp
void dsp_request(uint32_t* cmd);           // the audio service dsp::DSP; ipc_dsp.cpp
void cfg_request(uint32_t* cmd);           // the configuration service cfg:u; ipc_cfg.cpp
// main.cpp, before the game starts: the title's region and language bytes for cfg:u. known false:
// the image has no row, and its region or language request stops naming image_hash.
void cfg_title_set(bool known, uint64_t image_hash, uint8_t region, uint8_t language);
void hid_request(uint32_t* cmd);           // the input service hid:USER; ipc_hid.cpp
// the NFC service nfc:u; returns how long the caller sleeps after the reply, in ns; ipc_nfc.cpp
int64_t nfc_request(uint32_t* cmd);
void ndm_request(uint32_t* cmd);           // the network daemon manager ndm:u; ipc_ndm.cpp
void y2r_request(uint32_t* cmd);           // the YUV-to-RGB converter y2r:u; ipc_y2r.cpp
void err_request(uint32_t* cmd);           // the error display port err:f; ipc_err.cpp
struct KObject;
void fs_file_request(KObject* file, uint32_t* cmd);   // a file fs:USER opened; ipc_fs.cpp
void fs_dir_request(KObject* dir, uint32_t* cmd);     // a directory fs:USER opened; ipc_fs.cpp
// When no guest thread can run: queue the pending completions of GX commands or, with none
// pending, the VBlank of both screens for the game, and return the event to signal, or nullptr
// if the game cannot be told. *pair is set true only when the VBlank pair was queued; ipc_gsp.cpp.
KObject* gsp_vblank(bool* pair);
// True while GX completions wait to be queued by gsp_vblank; ipc_gsp.cpp.
bool gsp_completions_pending();
// True when gsp_vblank would queue something and return the event (it has no other effect);
// ipc_gsp.cpp.
bool gsp_idle_possible();
// The event the DSP signals once per audio frame, or nullptr before the game has registered it;
// ipc_dsp.cpp.
KObject* dsp_audio_frame();
// True once the start-up pipe write has started the DSP and while it is not asleep; ipc_dsp.cpp.
bool dsp_started();
// The guest's --audio-out argument: a WAV file that receives every audio frame the DSP's mixer
// makes. Called by main() before the game starts; false, with *why the reason, if the file cannot
// be created. Without it nothing is written; the mixer runs the same either way; ipc_dsp.cpp.
bool dsp_audio_out_set(const char* path, const char** why);
// At the idle of VBlank pair `frame` (from 1), called by threads.cpp with the scheduler's lock
// held: put the events to signal into events[] and return their count; ipc_hid.cpp. With no
// mapped shared block it writes nothing and returns 0. With --input-script it writes the PAD
// section and, when the script has a touch part, the touch section, and returns the PAD and touch
// events. A script HOME or SLEEP line queues its APT notification and returns that event first,
// leaving the input held as it was. A script GRAV writes the accelerometer entry every VBlank
// pair even while disabled, with its event only while enabled; without a gravity the
// accelerometer writes zeros only while enabled. With the gyroscope enabled it writes the ring
// update and its event. Events are in APT notification, PAD, touch, accelerometer, gyroscope
// order at the virtual clock's `ticks`.
// Up to kHidFrameEvents events are returned in one frame; one more stops by name, never overruns.
constexpr uint32_t kHidFrameEvents = 5;
uint32_t hid_input_frame(uint32_t frame, uint64_t ticks, KObject** events);
// The system's notification for the application (HOME or SLEEP) is queued for
// InquireNotification and the notification event of Initialize is returned for the caller to
// signal. Stops by name before Initialize or while a notification is still queued; ipc_apt.cpp.
KObject* apt_notify(uint32_t notification);
// Whether APT can take a notification now (ipc_apt.cpp): Initialize was answered and its start
// parameter received, none is queued, and no HOME or sleep transition is on its way. The app's
// events wait while it is false; the script's lines do not.
bool apt_can_notify();
// VRAM, mapped read-only under the ASSUMPTION in ipc_gsp.cpp and registered; called once by
// hle_init().
void gsp_vram_map();

// The guest's --romfs argument, "<file>:<offset>:<size>" (`romtool romfs-range` prints it):
// where the RomFS level-3 image lies in the user's own file. Called by main() before the game
// starts; false, with *why the reason, if the text is malformed or the range is not in the file.
bool fs_romfs_set(const char* spec, const char** why);
// The guest's --save-dir argument: the host directory of the save data, one subdirectory per
// archive; "build/save" when none is given. Called by main() before the game starts; false, with
// *why the reason, if the name is empty or too long.
bool fs_save_dir_set(const char* dir, const char** why);
// At start, once, before fs_save_recover: this process takes --save-dir's lock (flock on the
// directory, made if missing) and holds it until it ends, so that no two guests work in one save
// directory at once. false, with *why the reason, if it stays held or cannot be taken
// (ipc_fs.cpp).
bool fs_save_lock(const char** why);
// At start, once, before a savestate load: the save archive's changes a killed run left
// uncommitted are undone (ipc_fs.cpp, the commit), so the game finds the files of the last
// ControlArchive commit. false, with *why the reason, if --save-dir holds something else there.
bool fs_save_recover(const char** why);
// The save archive's commits are made durable by a helper thread (ipc_fs.cpp, the commit); these
// are a guest thread's ways to meet it. fs_save_check: a failed commit stops the run by name
// (hle_stop) - called at every fs:USER request and every VBlank. fs_save_drain: waits until every
// queued commit is on disk, then the check - before a savestate copies the save files and before
// END or ExitProcess. fs_save_end: at the process's end (hle_stop, END, ExitProcess, atexit),
// once: waits as fs_save_drain does, prints a failed commit's STOP line if none was printed, and
// removes the run's view of the archive; it never exits.
void fs_save_check();
void fs_save_drain();
void fs_save_end();
// The guest's --input-script argument: a text file of lines "<frame> <buttons>" with optional
// CPAD, GYRO, GRAV and TOUCH fields, and "@ open"/"@ romfs" anchors. Called by main() before the
// game starts; false, with *why the reason, if the file cannot be read or a line is malformed;
// ipc_hid.cpp.
bool hid_input_script_set(const char* path, const char** why);
// The guest's --record-input argument: a file, made anew with owner-only permissions, that
// receives the input HID takes from the app's samples (--boundary without --input-script), as an
// --input-script that replays it (ipc_hid.cpp, record_sample). False, with *why the reason, if the
// file cannot be made.
bool hid_input_record_set(const char* path, const char** why);
// --gx-hash <n>: keep the GX fingerprint (the command lists handed to the GPU, counted and
// hashed) and print it every n frames as "guest: gx frame <f> lists <c> hash <h>", as
// --record-input writes it into the record. False, with *why, for a bad n.
bool hid_input_gx_hash_set(const char* every, const char** why);
// One ProcessCommandList of `size` bytes at `list` (ipc_gsp.cpp) into the fingerprint, when one
// is kept.
void hid_input_gx_list(const void* list, uint32_t size);
// After every argument is read, look up the RomFS file of each "@ romfs" anchor of the script
// (fs_romfs_file) when --romfs was given; false, with *why the reason, if one is not a file there.
bool hid_input_script_resolve(const char** why);
// The events an anchor of the script waits for: the game asked to open the save file `name` ("/"
// and its name; ipc_fs.cpp, OpenFile), and the game read `size` bytes of the RomFS level-3 image
// at `offset` (FSFile Read).
void hid_input_open_seen(const char* name);
void hid_input_romfs_read_seen(uint64_t offset, uint64_t size);
// At the end of a --frames run: names the anchor of the script that was never seen, and how many
// of its lines were never held (nothing when every anchor was seen); ipc_hid.cpp.
void hid_input_report_unseen();
// The data of the RomFS file `path` ("/dir/name") in the level-3 image of --romfs: its offset
// there and its size, from the image's own directory and file tables. False, with *why the
// reason, if there is no --romfs, no such file, or the tables cannot be read; ipc_fs.cpp.
bool fs_romfs_file(const char* path, uint64_t* offset, uint64_t* size, const char** why);
// True once --romfs was given (fs_romfs_set); ipc_fs.cpp.
bool fs_romfs_given();
// The guest's --frames argument, a decimal number from 1 to 999999999: the run ends at the
// first idle after that many VBlank pairs ("guest: END after N frames", exit 4). Called by
// main() before the game starts; false, with *why the reason, if it is not such a number. Without
// it the run never ends this way; threads.cpp.
bool threads_frames_set(const char* text, const char** why);
// The guest's --stop-at-frame argument, the same kind of number: the run stops at the point
// --frames would end it, with "guest: STOP forced at frame N (test)" (exit 3) - a STOP the app's
// end screen and log can be tried with. threads.cpp.
bool threads_stop_at_set(const char* text, const char** why);
// The guest's --lever argument: a mask of experimental levers, one bit each, as a decimal
// number; the app passes its --ei lever extra here. Without it every bit is 0. Called by main()
// before the game starts; false, with *why the reason, if it is not a decimal number or names a
// bit no lever has. threads.cpp.
// Retired bits, refused like any unknown one: 0 (a hand-over wakes only the new owner; always so,
// threads.cpp hand_over), 1 (the write tracking's fault-ahead and bridged re-guard; always so,
// capture.cpp).
// Bit 2, kLeverDivider1: a measuring switch for the frame divider; runtime/guest/main.cpp.
constexpr uint32_t kLeverDivider1 = 1u << 2;
// Bit 3, kLeverPanel: a measuring switch for the top screen's vertical view; runtime/guest/main.cpp.
// This port implements neither lever, so main() refuses both by name.
constexpr uint32_t kLeverPanel = 1u << 3;
// Bit 8, kLeverTrack: a developer's switch that counts the write tracking's faults, mprotect calls
// and compared pages and prints them every 100 guest frames (capture_shape.h). It changes no
// record; it costs time of its own. Bit 4 stays unknown here: BananaOS's ship layout sets it
// (app/linux/cli.h kShipLever), bits 0 and 5 to 7 are the renderer's (runtime/pica/replay/pipeline.h).
constexpr uint32_t kLeverTrack = 1u << 8;
constexpr uint32_t kLeversKnown = kLeverDivider1 | kLeverPanel | kLeverTrack;
// The mask --lever gave (threads.cpp), for main() to apply what is not the scheduler's.
uint32_t lever_mask();
bool lever_set(const char* text, const char** why);

// The guest's --capture argument: a directory (made if missing) that receives capture.bin and
// index.bin, what the game hands to the GPU frame by frame. Called by main() before the game
// starts; false, with *why the reason, if the files cannot be created. Without it every
// capture_* call below does nothing; capture.cpp.
bool capture_set(const char* dir, const char** why);
// The guest's --boundary argument: the boundary file the app created (runtime/shared/boundary.h);
// each frame record is published into its frame queue as well. Called by main() before the game
// starts; false, with *why the reason, if the file cannot be opened or is not this build's layout;
// capture.cpp.
bool capture_boundary_set(const char* path, const char** why);
// The guest's --measure argument: with --capture or --boundary, a line "guest: MEASURE frames
// a-b ..." every that many frames, the guest's frame time split into stages; capture.cpp. False,
// with *why the reason, unless it is a number from 1 to 100000.
bool capture_measure_set(const char* text, const char** why);
// The code the process is about to exit with (0 ExitProcess, 3 STOP, 4 END), for the boundary's
// control page; called just before each exit().
void capture_exit_code(int code);
// --boundary: one audio frame of the DSP's mixer, raised at an idle, into the boundary's audio
// ring when the app reads it (runtime/shared/boundary.h, "Audio"): waits while the app has the
// high-water mark's frames unread; may end the run (the app's stop request, the app gone, a
// broken ring). Returns at once without --boundary or without a consumer; capture.cpp.
void capture_boundary_audio(const int16_t* frame);
// --measure: around each audio frame of the DSP (ipc_dsp.cpp, dsp_audio_frame), so that the
// MEASURE line names its time inside the game's; capture.cpp. Nothing without --measure.
void capture_dsp_begin();
void capture_dsp_end();
// --measure: the clock (0 while off), and an FSFile Read timed with it (capture.cpp).
uint64_t capture_measure_clock();
void capture_measure_read(uint32_t bytes, uint64_t t0, uint64_t t1);
// --boundary: the input sample the app wrote last into the boundary's input block
// (runtime/shared/boundary.h, "Input"), read without waiting for the app; false, and nothing
// set, without --boundary. *pad is this frame's buttons with the latch applied (boundary.h
// take_input: a button pressed and released since the last read is in it once), *latched the
// sample's latch word as written, *cpad the circle pad, gyro[0..2] the sample's accumulated
// angles yaw, pitch, roll, grav[0..2] the sample's gravity x, y, z (boundary.h, "Motion").
bool capture_boundary_input(uint32_t* pad, uint32_t* latched, uint32_t* touch_xy,
                            uint32_t* touch_down, uint32_t* cpad, uint32_t* gyro, int32_t* grav);
// --boundary: the app's system event (runtime/shared/boundary.h, "System events"), as APT's
// notification: 0 when the app wrote none since the last one taken, without --boundary, or when
// `can_take` is false - the event is then held (named once in the log) and returned at a later
// call. A word that is not an event the app writes stops by name.
uint32_t capture_boundary_event(uint32_t frame, bool can_take);
// --boundary's app_mark, the count of the player's marks the app wrote last (boundary.h,
// "Marks"); 0 without the boundary. capture.cpp.
uint32_t capture_boundary_mark();
// A GX command about to run: unless it is FlushCacheRegions, first the linear-heap bytes changed
// since they were last recorded, then its 8 words.
void capture_gx(const uint32_t* entry);
void capture_list(uint32_t addr, uint32_t size);        // ProcessCommandList's list, as it is now
// A word fill that still covers the entire range after both GX buffers were written.
void capture_fill(uint32_t addr, uint32_t size, uint32_t word);
void capture_memory(uint32_t addr, uint32_t size);      // guest bytes the GPU sees from now on
// The same for a flush outside a GX command: inside the linear heap only the 32-byte blocks the
// recording does not hold yet.
void capture_flush(uint32_t addr, uint32_t size);
void capture_framebuffer_info();                        // GSP's framebuffer info, as it is now
void capture_framebuffer_load();   // the same, as GSP loads it at a VBlank pair (FBLOAD)
// A system call is about to write these guest bytes (FSFile Read's pread): with --capture or
// --boundary the write tracking's read-only pages there become writable first.
void capture_will_write(uint32_t addr, uint32_t size);
void capture_frame(uint32_t frame);                     // VBlank pair `frame` was raised
// The end of the linear heap handed out so far: every linear allocation of ControlMemory lies
// from 0x30000000 up to this address (3dbrew "Memory Management",
// https://www.3dbrew.org/wiki/Memory_Management); a freed one is no longer guest memory;
// svc_memory.cpp.
uint32_t linear_heap_end();
// Client 0's framebuffer info in GSP's shared memory, or nullptr while the game has not mapped
// it; ipc_gsp.cpp.
const uint8_t* gsp_framebuffer_info();

#endif  // RUNTIME_HLE_IPC_H
