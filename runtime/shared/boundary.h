// The boundary between the 32-bit guest process and the 64-bit app: one file in the app's
// private storage that both map MAP_SHARED, and the protocol both sides run on it. The layout is
// a control page and a ring of frame slots, each slot one frame in the --capture record format
// (docs/pica-capture.md, "Frame record"), so the app and pica-replay consume the same bytes and
// this header does not define a frame's content a second time.
//
// Compiled by the guest (NDK armv7a, 32-bit), the app's native library (NDK aarch64) and the host
// tools (x86-64): only fixed-width fields, every offset and size pinned by static_assert, so a
// difference between the three compilers stops the build. The file never holds a pointer.
//
// Two wake-up words, each written by one side only, each a non-private futex the other side waits
// on. futex(2) (docs/reference/futex(2) - Linux man-pages 6.13.txt): FUTEX_WAIT "tests that the
// value at the futex word ... still contains the expected value val, and if so, then sleeps";
// without FUTEX_PRIVATE_FLAG the futex may be "shared with another process". A wait therefore
// only avoids a lost wake-up if every event the waiter waits for changes the word it waits on. A
// change of run_state or app_request would change no frame counter, and a wake sent between the
// waiter's check and its FUTEX_WAIT would be lost. So here the futex words are event counters
// (guest_signal, app_signal), bumped after every change the other side waits for, and the frame
// and part counters (frame_seq, frame_done, part_seq, part_done) are plain words beside them.
//
// Liveness. A waiter that times out counts it (guest_timeouts, app_timeouts; a test fails on any)
// and checks that the other side still exists. The app holds an exclusive flock(2) on the file for
// as long as it lives; the lock "is released ... when all such file descriptors have been closed"
// and "Locks created by flock() are preserved across an execve(2)" (docs/reference/flock(2) -
// Linux man-pages 6.13.txt), so the app opens the file O_CLOEXEC and the guest, which opens it
// itself, can take a shared lock only once the app has died: then the app is gone. The guest's end
// is what the app sees in run_state, and its exit code in exit_code.
//
// Layout version 2 adds input: the app's latest buttons and touch, one sample of three words at
// 0x100 of the control page, on cache lines of its own. One writer (the app's UI thread), one
// reader (the guest, once per frame); the file size and the frame slots do not move. See "Input"
// below. Version 3 adds two words to the sample, the circle pad (0x110) and the buttons pressed
// since the guest's last read (0x114), and one word the guest writes, the sequence number of the
// sample it read last (0x140, a cache line of its own): a press and release between two guest
// frames is then still seen for one frame ("The latch" below). Version 4 adds the audio ring: the
// guest's mixed audio frames, 160 stereo s16 samples each, in a ring of its own after the frame
// slots, with its indices and constants on the control page at 0x200-0x307. The app says at
// create() whether it reads the ring; only then does the guest write it and wait on it
// (back-pressure). See "Audio" below. Version 5 adds one word the app writes, app_event (0x180, a
// cache line of its own): the system's HOME and SLEEP for the game, the app's own leaving the
// screen. See "System events" below. Version 6 adds app_mark (0x1c0, a cache line of its own), the
// player's marks ("it stutters here"). See "Marks" below. Version 7 has each slot header carry the
// guest's publish time (publish_ns, 0x08), so the app can tell a frame published after the display
// needed it from one the app was late with. Version 8 adds savestates: the frame a run starts at
// (first_frame, a loaded state's), the app's save and load requests and the guest's answers, and
// the guest's ask for the renderer's part of a state. See "Savestates" below. Version 9 adds three
// more words in the input sample, the device's accumulated turn angles (0x118-0x123), for aiming
// by motion. See "Motion" below. Version 10 adds three more words in the input sample, the
// device's gravity (0x124-0x12f), so that the game's accelerometer correction keeps its "up"
// true. See "Motion" below. Version 11 lets a frame record larger than a slot cross the ring in
// parts: the slots are counted by part_seq (guest, 0x034) and part_done (app, 0x038), each slot
// header names its part, the frame's number of parts and the record's whole size (0x10-0x1b),
// and the app joins the parts of such a frame in a buffer of its own. See "Parts" below.
// Version 12 allows compact VRAM fills in live records (fill_record.h).
#ifndef RUNTIME_SHARED_BOUNDARY_H
#define RUNTIME_SHARED_BOUNDARY_H

#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>  // rename
#include <stdlib.h>  // realloc, free: the app's joined frame
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

// A test's hook between next()'s load of run_state and its load of frame_seq
// (tests/boundary/t_boundary_order.cpp forces the guest's last publish and stop there); empty
// in every build of the guest, the app and the tools.
#ifndef BOUNDARY_BETWEEN_LOADS
#define BOUNDARY_BETWEEN_LOADS()
#endif

namespace boundary {

constexpr uint32_t kMagic = 0x52444E42u;  // the bytes "BNDR" in file order
// 2: the input block; 3: stick, latch; 4: the audio ring; 5: app_event; 6: app_mark;
// 7: a slot's publish_ns; 8: savestates, first_frame and the state words; 9: the gyroscope's
// angles in the input sample; 10: the gravity in the input sample; 11: frames in parts
constexpr uint32_t kLayoutVersion = 12;
constexpr uint32_t kPage = 0x1000;
// The ring: one slot the guest writes, one the app renders, one ready.
constexpr uint32_t kFrameSlots = 3;
// One slot holds one part of a frame record ("Parts" below). This title's frames over 1800
// frames (host, issue #185, --frames 1800 --capture): 152 bytes at the median and the 95th
// percentile, 10,017,328 bytes frame 0, 16,780,696 bytes frame 99 (a flush of the whole linear
// heap); a later area load may record more. No slot size bounds a frame, so a frame larger than
// a slot goes in parts, and 8 MiB stays: every other frame fits one slot and is read in place.
constexpr uint32_t kFrameSlotBytes = 8u << 20;
constexpr uint32_t kSlotHeaderBytes = 0x40;
constexpr uint32_t kPartBytes = kFrameSlotBytes - kSlotHeaderBytes;   // a part's most bytes
// The audio ring ("Audio" below): after the frame slots, so that they and the input block do not
// move. One entry is one audio frame of the DSP: "160 samples per audio frame"
// (docs/reference/DSP Memory Region - 3dbrew.html) at "32728Hz" (docs/reference/Hardware -
// 3dbrew.html), stereo s16 interleaved left, right: the stream --audio-out writes.
constexpr uint32_t kAudioFrameSamples = 160;
constexpr uint32_t kAudioRate = 32728;
constexpr uint32_t kAudioFrameBytes = kAudioFrameSamples * 2 * 2;   // 640
// The guest waits while this many frames are unread (39.1 ms at 32728 Hz): two of the RG DS
// mixer's 20 ms bursts; the app may set another (audio_high_water), from 1 to kAudioRingFrames,
// without a layout change (measured on the device).
constexpr uint32_t kAudioHighWater = 8;
// The guest never writes past the high-water mark (it waits instead, and drops while the app is
// stalled, "Audio" below), so entries past it would never be filled: 128 (626 ms, sized for a
// guest that runs on past a stalled app) shrinks to 4 x the default high-water mark, room to
// raise it to 156 ms. 5 pages.
constexpr uint32_t kAudioRingFrames = 32;
constexpr uint32_t kAudioRingOffset = kPage + kFrameSlots * kFrameSlotBytes;
constexpr uint32_t kAudioRingBytes = kAudioRingFrames * kAudioFrameBytes;
constexpr uint32_t kFileBytes = kAudioRingOffset + kAudioRingBytes;
// Every wait ends after this many milliseconds unless the app sets another (wait_ms).
constexpr uint32_t kDefaultWaitMs = 100;

// run_state (guest) and app_request (app).
constexpr uint32_t kStarting = 0, kRunning = 1, kStopped = 2;
constexpr uint32_t kRun = 0, kStop = 1;

struct Control {              // offset 0, one page
  uint32_t magic;             // 0x000 app, before the guest starts
  uint32_t layout_version;    // 0x004 app
  uint32_t file_bytes;        // 0x008 app
  uint32_t frame_slots;       // 0x00c app
  uint32_t frame_slot_bytes;  // 0x010 app
  uint32_t run_state;         // 0x014 guest: kStarting, kRunning, kStopped
  int32_t exit_code;          // 0x018 guest, valid once kStopped
  uint32_t app_request;       // 0x01c app: kRun, kStop
  uint32_t wait_ms;           // 0x020 app: the timeout of every wait, both sides
  uint32_t guest_timeouts;    // 0x024 guest: waits that ended by their timeout
  uint32_t app_timeouts;      // 0x028 app: waits that ended by their timeout
  uint32_t frame_seq;         // 0x02c guest: frames whose every part is published
  uint32_t frame_done;        // 0x030 app: frames it has finished reading
  uint32_t part_seq;          // 0x034 guest: parts published (part p is in slot p % 3)
  uint32_t part_done;         // 0x038 app: parts whose slot it has given back
  uint8_t pad0[0x040 - 0x03c];
  uint32_t guest_signal;      // 0x040 guest; futex word the app waits on: +1 after each publish
                              //       and each change of run_state
  uint8_t pad1[0x080 - 0x044];
  uint32_t app_signal;        // 0x080 app; futex word the guest waits on: +1 after each change
                              //       of frame_done and of app_request
  uint8_t pad2[0x100 - 0x084];
  // 0x100 app: the input sample (struct Input below), read by the guest once per frame
  uint32_t input_seq;         // 0x100 even: the words below are one whole sample; odd: the app
                              //       is writing them (a sequence lock, see read_input)
  uint32_t input_pad;         // 0x104 PAD bits 0-11 as "PAD State" of docs/reference/HID Shared
                              //       Memory - 3dbrew.html (bit set = pressed); no other bit
  uint32_t input_touch_xy;    // 0x108 bottom-screen pixel: x (0-319) in bits 0-15, y (0-239) in
                              //       bits 16-31; 0 while not touched
  uint32_t input_touch_down;  // 0x10c 1 while the bottom screen is touched, else 0
  uint32_t input_cpad;        // 0x110 the circle pad: X (s16) in bits 0-15, Y (s16) in bits
                              //       16-31, each from -kCpadMax to kCpadMax, Y positive up
  uint32_t input_pressed;     // 0x114 PAD bits 0-11 held in any sample the app wrote since the
                              //       sample the guest acknowledged last (the latch)
  uint32_t input_gyro_yaw;    // 0x118 the device's accumulated turn angles ("Motion" below), in
  uint32_t input_gyro_pitch;  // 0x11c kGyroUnitsPerDegree units, each wrapping modulo 2^32
  uint32_t input_gyro_roll;   // 0x120
  int32_t input_grav_x;       // 0x124 the device's gravity ("Motion" below), in kGravityUnitsPerG
  int32_t input_grav_y;       // 0x128 units, in the lower panel's frame, each within
  int32_t input_grav_z;       // 0x12c +-kGravityMax; all three 0: none
  uint8_t pad3[0x140 - 0x130];
  uint32_t input_ack;         // 0x140 guest: the input_seq of the last sample it read
  uint8_t pad4[0x180 - 0x144];
  uint32_t app_event;         // 0x180 app: the newest system event in bits 0-7 (kEventHome,
                              //       kEventSleep), the count of events written in bits 8-31;
                              //       0 before the first ("System events" below)
  uint8_t pad4a[0x1c0 - 0x184];
  uint32_t app_mark;          // 0x1c0 app: the marks the player has made, in total
                              //       ("Marks" below); 0 before the first
  uint8_t pad4b[0x200 - 0x1c4];
  // 0x200-0x307: the audio ring ("Audio" below); each counter on a cache line of its
  // own, the app's constants together.
  uint32_t audio_written;     // 0x200 guest: audio frames written in total (frame n is in entry
                              //       n % kAudioRingFrames)
  uint8_t pad5[0x240 - 0x204];
  uint32_t audio_read;        // 0x240 app: audio frames it has finished reading, in total
  uint8_t pad6[0x280 - 0x244];
  uint32_t audio_signal;      // 0x280 app; futex word the guest waits on at the high-water mark:
                              //       +1 after each change of audio_read and of app_request
  uint8_t pad7[0x2c0 - 0x284];
  uint32_t audio_ring_frames;    // 0x2c0 app: kAudioRingFrames
  uint32_t audio_frame_samples;  // 0x2c4 app: kAudioFrameSamples
  uint32_t audio_rate;           // 0x2c8 app: kAudioRate
  uint32_t audio_high_water;     // 0x2cc app: the guest waits while this many frames are unread
  uint32_t audio_consumer;       // 0x2d0 app: 1 when it reads the ring, 0 when it does not (the
                                 //       guest then neither writes nor waits on it)
  uint8_t pad8[0x300 - 0x2d4];
  uint32_t audio_timeouts;    // 0x300 guest: audio waits that ended by their timeout
  uint32_t audio_dropped;     // 0x304 guest: audio frames not written because the app was stalled
  // Savestates (layout version 8; "Savestates" below).
  uint8_t pad9[0x340 - 0x308];
  uint32_t first_frame;       // 0x340 app, at create(): the frame the guest publishes first (0, or
                              //       a loaded state's); frame_seq and frame_done start there
  uint8_t pad10[0x380 - 0x344];
  uint32_t app_state;         // 0x380 app: the newest request, count << 8 | kStateSave or
                              //       kStateLoad; app_state_path its directory
  uint8_t pad11[0x3c0 - 0x384];
  uint32_t renderer_done;     // 0x3c0 app: the renderer_ask it answered, count << 8 | kRendererWritten
                              //       or kRendererNotWritten
  uint8_t pad12[0x400 - 0x3c4];
  uint32_t guest_state;       // 0x400 guest: its answer to app_state, count << 8 | kStateSaved,
                              //       kStateRefused or kStateLoading
  uint8_t pad13[0x440 - 0x404];
  uint32_t renderer_ask;      // 0x440 guest: count << 8 | 1, the renderer's part of a state wanted
  uint32_t renderer_frame;    // 0x444 guest: that state's frame (the app has finished every one before)
  uint8_t pad14[0x500 - 0x448];
  char app_state_path[512];   // 0x500 app: the directory of app_state, NUL-terminated
  char renderer_path[512];    // 0x700 guest: the directory renderer.bin goes into, NUL-terminated
  uint8_t pad15[0x1000 - 0x900];
};

struct SlotHeader {           // at the start of each slot
  uint32_t seq;               // 0x00 guest: the frame this slot holds a part of (frame k: k)
  uint32_t bytes_used;        // 0x04 guest: the part's size, at kSlotHeaderBytes
  uint64_t publish_ns;        // 0x08 guest: CLOCK_MONOTONIC ns when publish() made the part
                              //       readable (one clock for both processes)
  uint32_t part;              // 0x10 guest: which part of the frame, from 0
  uint32_t parts;             // 0x14 guest: the frame's number of parts
  uint32_t frame_bytes;       // 0x18 guest: the frame record's whole size
  uint8_t pad[kSlotHeaderBytes - 0x1c];
};

static_assert(offsetof(Control, magic) == 0x000 && offsetof(Control, layout_version) == 0x004);
static_assert(offsetof(Control, file_bytes) == 0x008 && offsetof(Control, frame_slots) == 0x00c);
static_assert(offsetof(Control, frame_slot_bytes) == 0x010 && offsetof(Control, run_state) == 0x014);
static_assert(offsetof(Control, exit_code) == 0x018 && offsetof(Control, app_request) == 0x01c);
static_assert(offsetof(Control, wait_ms) == 0x020 && offsetof(Control, guest_timeouts) == 0x024);
static_assert(offsetof(Control, app_timeouts) == 0x028 && offsetof(Control, frame_seq) == 0x02c);
static_assert(offsetof(Control, frame_done) == 0x030 && offsetof(Control, part_seq) == 0x034 &&
              offsetof(Control, part_done) == 0x038);
static_assert(offsetof(Control, guest_signal) == 0x040 && offsetof(Control, app_signal) == 0x080);
static_assert(offsetof(Control, input_seq) == 0x100 && offsetof(Control, input_pad) == 0x104);
static_assert(offsetof(Control, input_touch_xy) == 0x108 &&
              offsetof(Control, input_touch_down) == 0x10c);
static_assert(offsetof(Control, input_cpad) == 0x110 && offsetof(Control, input_pressed) == 0x114);
static_assert(offsetof(Control, input_gyro_yaw) == 0x118 &&
              offsetof(Control, input_gyro_pitch) == 0x11c &&
              offsetof(Control, input_gyro_roll) == 0x120);
static_assert(offsetof(Control, input_grav_x) == 0x124 && offsetof(Control, input_grav_y) == 0x128 &&
              offsetof(Control, input_grav_z) == 0x12c);
static_assert(offsetof(Control, input_ack) == 0x140 && offsetof(Control, app_event) == 0x180);
static_assert(offsetof(Control, app_mark) == 0x1c0);
static_assert(offsetof(Control, audio_written) == 0x200 && offsetof(Control, audio_read) == 0x240);
static_assert(offsetof(Control, audio_signal) == 0x280);
static_assert(offsetof(Control, audio_ring_frames) == 0x2c0 &&
              offsetof(Control, audio_frame_samples) == 0x2c4);
static_assert(offsetof(Control, audio_rate) == 0x2c8 && offsetof(Control, audio_high_water) == 0x2cc);
static_assert(offsetof(Control, audio_consumer) == 0x2d0);
static_assert(offsetof(Control, audio_timeouts) == 0x300 && offsetof(Control, audio_dropped) == 0x304);
static_assert(offsetof(Control, first_frame) == 0x340 && offsetof(Control, app_state) == 0x380);
static_assert(offsetof(Control, renderer_done) == 0x3c0 && offsetof(Control, guest_state) == 0x400);
static_assert(offsetof(Control, renderer_ask) == 0x440 && offsetof(Control, renderer_frame) == 0x444);
static_assert(offsetof(Control, app_state_path) == 0x500 && offsetof(Control, renderer_path) == 0x700);
static_assert(kAudioFrameBytes == 640 && kAudioRingOffset == 0x1801000 && kAudioRingBytes == 0x5000);
static_assert(kAudioRingOffset % kPage == 0 && kAudioRingBytes % kPage == 0 && kFileBytes == 0x1806000);
static_assert(kAudioHighWater >= 1 && kAudioHighWater <= kAudioRingFrames);
static_assert(sizeof(Control) == kPage);
static_assert(offsetof(SlotHeader, seq) == 0 && offsetof(SlotHeader, bytes_used) == 4);
static_assert(offsetof(SlotHeader, publish_ns) == 8 && offsetof(SlotHeader, part) == 0x10 &&
              offsetof(SlotHeader, parts) == 0x14 && offsetof(SlotHeader, frame_bytes) == 0x18);
static_assert(sizeof(SlotHeader) == kSlotHeaderBytes);
static_assert(kFrameSlotBytes % kPage == 0 && kFileBytes % kPage == 0);
// The words are accessed with the compilers' __atomic builtins (GCC and Clang, all three
// builds; the NDK's C++ library has no std::atomic_ref): a futex word is a plain 32-bit word.
static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0));

// --- the mapped file --------------------------------------------------------------------------
// The app's buffer for a frame in parts ("Parts" below): owned by its Map, freed with it, never
// copied (a copy would free it twice).
struct Joined {
  uint8_t* bytes = nullptr;
  uint32_t capacity = 0;
  Joined() = default;
  Joined(const Joined&) = delete;
  Joined& operator=(const Joined&) = delete;
  Joined(Joined&& o) noexcept : bytes(o.bytes), capacity(o.capacity) { o.bytes = nullptr, o.capacity = 0; }
  Joined& operator=(Joined&& o) noexcept {
    if (this != &o) free(bytes), bytes = o.bytes, capacity = o.capacity, o.bytes = nullptr, o.capacity = 0;
    return *this;
  }
  ~Joined() { free(bytes); }
};

struct Map {
  Control* control = nullptr;
  uint8_t* base = nullptr;  // the whole file
  int fd = -1;
  // The app's side of "Parts" below, in this process only.
  Joined joined;            // the parts of a frame larger than a slot, joined
  uint32_t joined_parts = 0;  // parts of the frame being joined copied so far (0: none open)
  uint32_t joined_bytes = 0;  // its whole size, from its first part
  bool in_slot = false;     // the frame next() returned last is read in its slot: done() frees it
  uint64_t got_ns = 0;      // the publish time of the frame next() returned last (its last part)
};

// The slot of part p (parts, not frames, go round the ring: "Parts" below).
inline uint8_t* slot(const Map& m, uint32_t p) {
  return m.base + kPage + (p % kFrameSlots) * kFrameSlotBytes;
}

inline uint32_t load(const uint32_t& word) { return __atomic_load_n(&word, __ATOMIC_ACQUIRE); }
inline void store(uint32_t& word, uint32_t value) {
  __atomic_store_n(&word, value, __ATOMIC_RELEASE);
}

// futex(2): FUTEX_WAKE of every waiter; FUTEX_WAIT with a relative CLOCK_MONOTONIC timeout.
inline void wake(uint32_t& word) {
  syscall(SYS_futex, &word, FUTEX_WAKE, 0x7FFFFFFF, nullptr, nullptr, 0);
}
inline void signal(uint32_t& word) {
  __atomic_fetch_add(&word, 1, __ATOMIC_ACQ_REL);
  wake(word);
}
// Sleeps while `word` holds `seen`, at most `ms` milliseconds. False when the timeout ended it.
inline bool wait(uint32_t& word, uint32_t seen, uint32_t ms) {
  struct timespec t = {time_t(ms / 1000), long(ms % 1000) * 1000000L};
  for (;;) {
    if (syscall(SYS_futex, &word, FUTEX_WAIT, seen, &t, nullptr, 0) == 0) return true;
    if (errno == EAGAIN) return true;  // the word changed before the wait began
    if (errno == ETIMEDOUT) return false;
    if (errno != EINTR) return true;   // the caller re-checks every condition
  }
}

// --- input ------------------------------------------------------------------------------------
// One sample: the buttons and the touch the app saw last.
struct Input {
  uint32_t pad = 0;         // PAD bits 0-11
  uint32_t touch_xy = 0;    // x | y << 16, 0 while not touched
  uint32_t touch_down = 0;  // 1 while touched
  uint32_t cpad = 0;        // the circle pad: X (s16) | Y (s16) << 16, 0 centred
  uint32_t pressed = 0;     // the latch: set by write_sample(), not by its caller
  uint32_t gyro_yaw = 0;    // the accumulated angles ("Motion" below)
  uint32_t gyro_pitch = 0;
  uint32_t gyro_roll = 0;
  int32_t grav_x = 0;       // the gravity ("Motion" below); all 0: none
  int32_t grav_y = 0;
  int32_t grav_z = 0;
};
constexpr uint32_t kPadMask = 0xFFFu;  // the twelve buttons of "PAD State", bits 0-11
constexpr uint32_t kTouchWidth = 320, kTouchHeight = 240;  // the 3DS bottom screen
// The circle pad's range: docs/reference/HID Shared Memory - 3dbrew.html, PAD entry +0xC, "The
// range for these fields is approximately: -0x9C (bottom/left) - 0x9C(top/right)".
constexpr int32_t kCpadMax = 0x9C;
inline uint32_t cpad_word(int32_t x, int32_t y) { return (uint32_t(x) & 0xFFFFu) | uint32_t(y) << 16; }

// A sequence lock, so that a read never mixes two samples and the guest never waits for the app
// (a design decision). Its correctness rests on the fence rules of the C++ memory
// model ([atomics.fences]: a release fence before a relaxed store synchronises with an acquire
// fence after a relaxed load that reads it), which no page in docs/reference/ holds, and on the
// compilers emitting a DMB for those fences on armv7a and aarch64: measured by
// tests/boundary/t_input on the host and on the RG DS. The writer makes input_seq odd, issues a
// release fence, stores the words (relaxed atomics) and makes input_seq even again with a
// release store; the reader loads input_seq (acquire), the words (relaxed), issues an acquire
// fence and loads input_seq again: equal and even, the words are one sample. Every access is a
// 32-bit __atomic, as for the futex words above, so none is a data race. One writer only: two
// would need a lock between them; the app's UI and sensor threads write under its lock g_mu.
inline void write_input(Control& c, const Input& in) {
  const uint32_t s = __atomic_load_n(&c.input_seq, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_seq, s + 1, __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  __atomic_store_n(&c.input_pad, in.pad, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_touch_xy, in.touch_xy, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_touch_down, in.touch_down, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_cpad, in.cpad, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_pressed, in.pressed, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_gyro_yaw, in.gyro_yaw, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_gyro_pitch, in.gyro_pitch, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_gyro_roll, in.gyro_roll, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_grav_x, in.grav_x, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_grav_y, in.grav_y, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_grav_z, in.grav_z, __ATOMIC_RELAXED);
  __atomic_store_n(&c.input_seq, s + 2, __ATOMIC_RELEASE);
}

// Reads one whole sample into *out (and its input_seq into *seq when given). It tries `tries`
// times and never waits: false when every try met the writer in the middle of a write (the
// caller then keeps the sample it had).
inline bool read_input(const Control& c, Input* out, uint32_t tries = 64, uint32_t* seq = nullptr) {
  for (uint32_t i = 0; i < tries; ++i) {
    const uint32_t s0 = __atomic_load_n(&c.input_seq, __ATOMIC_ACQUIRE);
    Input in;
    in.pad = __atomic_load_n(&c.input_pad, __ATOMIC_RELAXED);
    in.touch_xy = __atomic_load_n(&c.input_touch_xy, __ATOMIC_RELAXED);
    in.touch_down = __atomic_load_n(&c.input_touch_down, __ATOMIC_RELAXED);
    in.cpad = __atomic_load_n(&c.input_cpad, __ATOMIC_RELAXED);
    in.pressed = __atomic_load_n(&c.input_pressed, __ATOMIC_RELAXED);
    in.gyro_yaw = __atomic_load_n(&c.input_gyro_yaw, __ATOMIC_RELAXED);
    in.gyro_pitch = __atomic_load_n(&c.input_gyro_pitch, __ATOMIC_RELAXED);
    in.gyro_roll = __atomic_load_n(&c.input_gyro_roll, __ATOMIC_RELAXED);
    in.grav_x = __atomic_load_n(&c.input_grav_x, __ATOMIC_RELAXED);
    in.grav_y = __atomic_load_n(&c.input_grav_y, __ATOMIC_RELAXED);
    in.grav_z = __atomic_load_n(&c.input_grav_z, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const uint32_t s1 = __atomic_load_n(&c.input_seq, __ATOMIC_RELAXED);
    if (s0 == s1 && (s0 & 1) == 0) {
      *out = in;
      if (seq != nullptr) *seq = s0;
      return true;
    }
  }
  return false;
}

// --- the latch --------------------------------------------------------------------------------
// The guest reads the block once per frame and the app writes it at every event, so a press and
// release between two reads left no trace. Now each sample also carries `pressed`, the OR of the
// buttons of every sample the app wrote since the one the guest acknowledged last, and the guest
// takes `pad | pressed` for a sample it has not taken before and `pad` alone for one it has
// (take_input): a press shorter than a frame is held for exactly the next frame the guest reads,
// and a held button is unchanged. A design decision; the alternative of holding a release back
// in the app needs a timer and a second writer.
//
// Each word still has one writer: the sample's words the app (write_sample, UI/sensor thread), the
// acknowledgement input_ack the guest (take_input, release store after its read). The app loads
// input_ack (acquire) before it writes a sample; equal to the input_seq of the app's own last
// sample, the guest has read that sample, which held every latched button, so the latch starts
// again from the new sample's buttons. A guest that reads the last sample just after the app
// loaded input_ack (not yet equal) makes the app keep the latch one sample longer: the button is
// then seen in one more frame, never in none. A failed read (every try met a write) takes and
// acknowledges nothing.
struct Latch {
  uint32_t pressed = 0;  // the buttons latched since the guest's last acknowledged sample
};

// The app: writes `in` (its pressed field is ignored) with the latch.
inline void write_sample(Control& c, Latch& l, Input in) {
  const uint32_t mine = __atomic_load_n(&c.input_seq, __ATOMIC_RELAXED);  // the app's own word
  if (__atomic_load_n(&c.input_ack, __ATOMIC_ACQUIRE) == mine) l.pressed = 0;
  l.pressed |= in.pad & kPadMask;
  in.pressed = l.pressed;
  write_input(c, in);
}

struct Reader {
  Input last;         // the last sample read (kept when a read fails)
  uint32_t seq = 1;   // its input_seq; odd: no sample taken yet (input_seq is even after a write)
  bool taken = false; // whether `last` has already given its latched buttons to a frame
};

// The guest, once per frame: reads the latest sample into r.last (the old one is kept when every
// try met a write) and returns the buttons of this frame: pad | pressed for a sample not taken
// before, pad for one already taken. Acknowledges the sample it read.
inline uint32_t take_input(Control& c, Reader& r) {
  uint32_t seq = 0;
  Input in;
  if (read_input(c, &in, 64, &seq)) {
    if (seq != r.seq) r.taken = false;
    r.last = in;
    r.seq = seq;
    __atomic_store_n(&c.input_ack, seq, __ATOMIC_RELEASE);
  }
  const uint32_t buttons = r.taken ? r.last.pad : r.last.pad | r.last.pressed;
  r.taken = true;
  return buttons;
}

// --- motion -----------------------------------------------------------------------------------
// Aiming by motion: the app integrates its gyroscope and writes, with every sample, the angles
// the device has turned through since the app began, one word per axis; the guest takes the
// difference to the angles of the sample it read before (gyro_delta) and gives the game that
// turn. Angles, not rates: a sample the guest never reads loses no turn, since the next one holds
// it, and the app's sensor rate is the app's alone.
// Units: kGyroUnitsPerDegree (2^-16 degree, 0.0000153 degree, so a word spans 65536 degrees
// before it wraps); the app keeps its sum modulo 2^32 and writes it as is, the guest's
// differences are taken modulo 2^32 (two's complement), so the wrap is never seen as a turn as
// long as the device turns less than 32768 degrees between two of the guest's reads.
// The axes are the player's, not the 3DS's sensor axes (the app maps its sensor's into these,
// the guest these into the game's):
//  - yaw: positive when the device turns to the left, counter-clockwise seen from above;
//  - pitch: positive when the device's far edge (away from the player) tilts up;
//  - roll: positive when the device rolls clockwise as the player sees it.
// A new file holds 0 on each axis, as does a sample the app writes before its sensor runs.
constexpr int32_t kGyroUnitsPerDegree = 1 << 16;

// The turn from the angle `before` to the angle `now`, on one axis: the difference modulo 2^32.
inline int32_t gyro_delta(uint32_t now, uint32_t before) { return int32_t(now - before); }

// Gravity: the app also writes, with every sample, the gravity its
// accelerometer reads, low-passed, so that the guest can give the game the direction of "down"
// at all times. The vector is the accelerometer's own sense (`docs/reference/SensorEvent -
// Android Developers.txt`, Sensor.TYPE_ACCELEROMETER: a device lying flat on a table reads
// +9.81 on z), in the lower panel's frame: x to the right, y up the lower screen (away from the
// player holding it), z out of the lower screen; kGravityUnitsPerG units, each word within
// +-kGravityMax. All three words 0 is "no gravity": no accelerometer, aiming by motion off, or
// no accelerometer event yet; the guest then keeps its previous behaviour. A design decision:
// 1/512 g is fine enough for the game and coarse enough that a still device's noise rarely
// changes a word; +-kGravityMax (64 g) holds any accelerometer's range.
// ASSUMPTION: the game's accelerometer reader scales each unit by 1/512 g and takes 1 as one
// g; flips if the game image's accelerometer path reads another scale.
constexpr int32_t kGravityUnitsPerG = 512;
constexpr int32_t kGravityMax = 32767;

// --- system events ----------------------------------------------------------------------------
// A 3DS tells an application when the user presses HOME or closes the shell, and the application
// pauses and resumes itself (runtime/hle/ipc_apt.cpp). The app tells the game the same when it
// leaves the screen: HOME, or SLEEP when the screen went off. One
// writer, the app's UI thread (send_event), one reader, the guest, once per frame (load_event),
// which never waits for it and never writes it: it keeps the last word it took, and a word that
// differs from it is a new event. A word holds the newest event and a count, so an event written
// twice in a row is still new, and of several written between two takes the newest is the one
// taken: the user's last step decides (several HOMEs while the app is away are one HOME). The
// guest holds a new event, without taking it, for as long as APT cannot take a notification (the
// game's own HOME or sleep still on its way, or APT not yet started), and takes it at a later
// frame. A design decision: a queue would make the guest replay a pause the user
// has long ended. The word wakes nobody: while the app is away the guest waits on the full frame
// queue (back-pressure), and the event is taken at the guest's next frame, before or after
// the app is back.
constexpr uint32_t kEventHome = 1, kEventSleep = 2;

// The app: `kind` is kEventHome or kEventSleep. The count wraps within its 24 bits; the word is
// never 0 again, since `kind` is not.
inline void send_event(Control& c, uint32_t kind) {
  const uint32_t last = __atomic_load_n(&c.app_event, __ATOMIC_RELAXED);   // the app's own word
  const uint32_t count = ((last >> 8) + 1) & 0xFFFFFFu;
  store(c.app_event, count << 8 | (kind & 0xFFu));
}

// The guest: the word as the app wrote it last.
inline uint32_t load_event(const Control& c) { return load(c.app_event); }

// --- marks ------------------------------------------------------------------------------------
// The player presses the mark key (the app's L3) where the game stutters; the guest writes the
// mark into its log and its input record at the frame it reads it, so the place can be found in
// the replay. One writer, the app's UI thread (send_mark), one reader, the guest, once per frame
// where it reads the input sample (load_mark), never waiting for it: the word counts the marks,
// and a count that differs from the one the guest took last is a new mark (several between two
// frames are one, named by the newest count). It wraps at 2^32 and wakes nobody.
inline void send_mark(Control& c) { store(c.app_mark, __atomic_load_n(&c.app_mark, __ATOMIC_RELAXED) + 1); }

// The guest: the count as the app wrote it last.
inline uint32_t load_mark(const Control& c) { return load(c.app_mark); }

// --- savestates -------------------------------------------------------------------------------
// A state has two parts: the guest's (guest.bin and the save files) and the renderer's
// (renderer.bin, what the app's replay session holds that the next frame depends on: the PICA's
// register file and shader memory, VRAM and the linear heap as it has them, the screens). The
// guest writes its part at a VBlank pair (the save point) and asks the app for the renderer's
// before it puts the directory in place; the app writes it once it has finished every frame
// before the state's - the guest published the last of them just before the ask and publishes
// nothing more until it has the answer, so the app's session is then exactly at the state.
// Words of one writer each, as above:
//  - app_state (app): a request, count << 8 | kind, its directory in app_state_path, written
//    before the word (release store); the guest takes it at its next VBlank pair (it never waits
//    for one), and the newest of several between two pairs. One at a time: the app writes the
//    next only after guest_state answered this one, so app_state_path is not rewritten while the
//    guest may read it.
//  - guest_state (guest): the answer, the request's count << 8 | kStateSaved, kStateRefused or
//    kStateLoading, and the STATE line in the guest's log. A save is made at that pair with the
//    two parts; a load is not made by this guest: it ends (kStateLoading, exit 7, "guest: END the
//    app asked for a load ...") and the app starts a new guest with --state-load <dir>, a new
//    boundary file (create() with first_frame the state's frame) and its session from the
//    state's renderer.bin. The guest answers kStateLoading only for a directory holding a
//    guest.bin of its image and format and a renderer.bin.
//  - renderer_ask (guest): count << 8 | 1, renderer_path (the directory, absolute) and
//    renderer_frame (the state's frame) written first; then guest_signal is bumped. next()
//    returns kAsk while it is open and no frame is waiting; the app writes
//    <renderer_path>/renderer.bin and answers with renderer_done (renderer_answer()), which bumps
//    app_signal. The guest waits for it as publish() waits for a slot: the stop request and the
//    app found gone end the wait (and the run, as at a publish).
// A design decision: the app restarts the guest for a load, because a guest's threads cannot be
// replaced inside a running process.
constexpr uint32_t kStateSave = 1, kStateLoad = 2;
constexpr uint32_t kStateSaved = 1, kStateRefused = 2, kStateLoading = 3;
constexpr uint32_t kRendererWritten = 1, kRendererNotWritten = 2;
constexpr uint32_t kStatePathBytes = 512;

// The app: asks for a save or a load (kStateSave, kStateLoad) of directory `dir`; false when the
// path does not fit (nothing is written).
inline bool request_state(Control& c, uint32_t kind, const char* dir) {
  const size_t n = strlen(dir);
  if (n == 0 || n >= kStatePathBytes) return false;
  memcpy(c.app_state_path, dir, n + 1);
  const uint32_t last = __atomic_load_n(&c.app_state, __ATOMIC_RELAXED);   // the app's own word
  store(c.app_state, (((last >> 8) + 1) & 0xFFFFFFu) << 8 | (kind & 0xFFu));
  return true;
}

// The guest: the request word as the app wrote it last, its directory copied into `dir`
// (kStatePathBytes) with a NUL at the end whatever the app wrote.
inline uint32_t load_state_request(const Control& c, char* dir) {
  const uint32_t word = load(c.app_state);
  memcpy(dir, c.app_state_path, kStatePathBytes);
  dir[kStatePathBytes - 1] = '\0';
  return word;
}

// The guest: its answer to request word `word` (its count): kStateSaved, kStateRefused or
// kStateLoading.
inline void answer_state(Map& m, uint32_t word, uint32_t result) {
  store(m.control->guest_state, (word & ~0xFFu) | (result & 0xFFu));
  signal(m.control->guest_signal);
}

enum class Ask { kWritten, kNotWritten, kStop, kGone };
inline bool app_gone(const Map& m);   // the guest's, below

// The guest: asks the app for the renderer's part of the state of frame `frame` in directory
// `dir` (absolute, shorter than kStatePathBytes) and waits for the answer (above).
inline Ask ask_renderer(Map& m, uint32_t frame, const char* dir) {
  Control& c = *m.control;
  const size_t n = strlen(dir);
  if (n >= kStatePathBytes) return Ask::kNotWritten;
  memcpy(c.renderer_path, dir, n + 1);
  store(c.renderer_frame, frame);
  const uint32_t count = ((__atomic_load_n(&c.renderer_ask, __ATOMIC_RELAXED) >> 8) + 1) & 0xFFFFFFu;
  store(c.renderer_ask, count << 8 | 1);
  signal(c.guest_signal);
  for (;;) {
    const uint32_t seen = load(c.app_signal);
    const uint32_t done = load(c.renderer_done);
    if ((done >> 8) == count)
      return (done & 0xFF) == kRendererWritten ? Ask::kWritten : Ask::kNotWritten;
    if (load(c.app_request) == kStop) return Ask::kStop;
    if (!wait(c.app_signal, seen, c.wait_ms)) {
      store(c.guest_timeouts, c.guest_timeouts + 1);
      if (app_gone(m)) return Ask::kGone;
    }
  }
}

// The app, after next() returned kAsk: the open ask's frame and directory (into `dir`,
// kStatePathBytes, NUL-terminated whatever the guest wrote) and its count.
inline uint32_t renderer_asked(const Control& c, uint32_t* frame, char* dir) {
  const uint32_t word = load(c.renderer_ask);
  *frame = load(c.renderer_frame);
  memcpy(dir, c.renderer_path, kStatePathBytes);
  dir[kStatePathBytes - 1] = '\0';
  return word >> 8;
}

// The app: answers ask `count`: renderer.bin was written into its directory, or not.
inline void renderer_answer(Map& m, uint32_t count, bool written) {
  store(m.control->renderer_done, count << 8 | (written ? kRendererWritten : kRendererNotWritten));
  signal(m.control->app_signal);
}

// --- the app ----------------------------------------------------------------------------------
// Creates (or, once it holds the lock, empties) the file, maps it, writes the identity and the
// sizes, and takes the exclusive lock that tells the guest the app is alive. Before the guest is
// started.
// audio_consumer: the app reads the audio ring (read_audio) and so paces the guest
// (back-pressure); high_water: the guest's wait mark, 1 to kAudioRingFrames.
// first_frame: the frame the guest publishes first, a loaded state's (0 for a run from the
// start); the frames before it count as published and read.
inline bool create(const char* path, uint32_t wait_ms, Map* m, const char** why,
                   bool audio_consumer = false, uint32_t high_water = kAudioHighWater,
                   uint32_t first_frame = 0) {
  // The file at `path` is opened without O_TRUNC, and a create on a path that an earlier run's
  // app still holds (the app's next activity before the last one's run is released) fails by
  // the lock and changes nothing; truncated at open(2), the file shrank under that run's
  // mappings and their next access raised SIGBUS.
  // The lock says only that the earlier *app* is gone - its guest may still run, mapping the
  // file, until its next wait times out and it ends by name ("the app is gone", app_gone()). So
  // the earlier file is never shrunk at all: the new run's file is made beside it (<path>.new,
  // sized, locked) and renamed over `path` - rename(2) replaces the name, while an earlier guest
  // keeps its own mapping of the old file, whole, until it ends. The old file's lock is held
  // until the rename is done and checked to be the file at `path` then, so two creates at once
  // never both pass.
  *why = "cannot create the boundary file";
  m->fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (m->fd < 0) return false;
  *why = "cannot lock the boundary file";
  if (flock(m->fd, LOCK_EX | LOCK_NB) != 0) return false;
  struct stat held, named;
  if (fstat(m->fd, &held) != 0 || stat(path, &named) != 0 || held.st_dev != named.st_dev ||
      held.st_ino != named.st_ino)
    return false;  // another create replaced the file between our open and our lock
  *why = "cannot make the new boundary file";
  char fresh[4096];
  const size_t length = strlen(path);
  if (length + sizeof ".new" > sizeof fresh) return false;
  memcpy(fresh, path, length);
  memcpy(fresh + length, ".new", sizeof ".new");
  const int fd = open(fresh, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  if (flock(fd, LOCK_EX | LOCK_NB) != 0 || ftruncate(fd, kFileBytes) != 0 ||
      rename(fresh, path) != 0) {
    unlink(fresh);
    close(fd);
    return false;
  }
  close(m->fd);  // the old file's lock: released only now, with the new file in its place
  m->fd = fd;
  *why = "cannot map the boundary file";
  void* p = mmap(nullptr, kFileBytes, PROT_READ | PROT_WRITE, MAP_SHARED, m->fd, 0);
  if (p == MAP_FAILED) return false;
  m->base = static_cast<uint8_t*>(p);
  m->control = reinterpret_cast<Control*>(p);
  Control& c = *m->control;
  c.layout_version = kLayoutVersion;
  c.file_bytes = kFileBytes;
  c.frame_slots = kFrameSlots;
  c.frame_slot_bytes = kFrameSlotBytes;
  c.wait_ms = wait_ms;
  c.audio_ring_frames = kAudioRingFrames;
  c.audio_frame_samples = kAudioFrameSamples;
  c.audio_rate = kAudioRate;
  c.audio_high_water = high_water;
  c.audio_consumer = audio_consumer ? 1 : 0;
  c.first_frame = first_frame;
  c.frame_seq = first_frame;
  c.frame_done = first_frame;
  c.part_seq = 0;
  c.part_done = 0;
  m->joined_parts = 0;
  m->in_slot = false;
  store(c.magic, kMagic);
  return true;
}

// What the app's wait for the next frame found. kAsk: no frame k yet, and the guest
// asks for the renderer's part of a state (renderer_asked(), "Savestates" below).
enum class Next { kFrame, kStopped, kTimeout, kAsk };

inline bool renderer_ask_open(const Control& c) {
  return (load(c.renderer_ask) >> 8) != (__atomic_load_n(&c.renderer_done, __ATOMIC_RELAXED) >> 8);
}

// Parts. A frame record of more than kPartBytes is published in parts of kPartBytes, the last
// holding the rest; each part takes the next slot of the ring as a frame of one part does, so
// the ring counts parts (part_seq, part_done) and frames apart (frame_seq, frame_done). The guest
// waits for a free slot before each part; the app copies each part of such a frame into its own
// buffer (Map::joined) and gives the slot back at once, so a frame of any size crosses three
// slots. A frame of one part is read in its slot, as before layout version 11, and its slot is
// given back by done(). The guest stores frame_seq = k + 1 before the part_seq of frame k's last
// part (both release): an app that has read that part also sees the frame counted.
//
// Waits for frame `k` (the next the app has not read): kFrame with the frame's record in
// *record and its size in *size, checked against k (each part's slot header: frame, part, number
// of parts and whole size; the first part's record header: its own frame number and size);
// kStopped when the guest has ended and published no whole frame k (a frame cut by the guest's
// end is not returned); kTimeout after one wait ended by its timeout (counted), so the caller can
// check that the guest process is alive and call again (the parts joined so far are kept). A slot
// that does not hold the part its sequence numbers name is a broken protocol: *why says so and
// kStopped is returned with *bad set; so is a frame the app cannot hold, and a call before
// done() of the frame read last. The record stays valid until done(m, k).
inline Next next(Map& m, uint32_t k, const uint8_t** record, uint32_t* size, bool* bad,
                 const char** why) {
  Control& c = *m.control;
  *bad = false;
  if (m.in_slot) {   // that frame's slot is the next part's place in the ring: done() first
    *bad = true;
    *why = "next() before done() of the frame read in its slot";
    return Next::kStopped;
  }
  for (;;) {
    const uint32_t seen = load(c.guest_signal);
    // run_state before part_seq: the guest stores its last part_seq
    // and then run_state, both with release order, so a reader that sees kStopped here also sees
    // the last part below. Loaded in the other order, a publish and a stop falling between the
    // two loads ended the read one frame short with no error.
    const bool stopped = load(c.run_state) == kStopped;
    BOUNDARY_BETWEEN_LOADS();
    const uint32_t p = __atomic_load_n(&c.part_done, __ATOMIC_RELAXED);  // the app's own word
    const uint32_t ahead = load(c.part_seq) - p;  // differences: a wrap does no harm
    if (ahead >= 1 && ahead <= kFrameSlots) {
      // Each field of the slot is read once from shared memory, then checked and used as read.
      const uint8_t* s = slot(m, p);
      const uint8_t* r = s + kSlotHeaderBytes;
      uint32_t seq, used, part, parts, total;
      uint64_t ns;
      memcpy(&seq, s, 4);
      memcpy(&used, s + 4, 4);
      memcpy(&ns, s + 8, 8);
      memcpy(&part, s + 0x10, 4);
      memcpy(&parts, s + 0x14, 4);
      memcpy(&total, s + 0x18, 4);
      bool ok = seq == k && total >= 16 && parts == (total - 1) / kPartBytes + 1 &&
                part == m.joined_parts && part < parts &&
                used == (part + 1 < parts ? kPartBytes : total - part * kPartBytes) &&
                (part == 0 || total == m.joined_bytes);
      if (ok && part == 0) {
        uint32_t magic, number, bytes;
        memcpy(&magic, r, 4);
        memcpy(&number, r + 4, 4);
        memcpy(&bytes, r + 8, 4);
        ok = magic == 0x4D415246u && number == k && bytes == total;
      }
      if (!ok) {
        *bad = true;
        *why = "a slot does not hold the part of the frame its sequence numbers name";
        return Next::kStopped;
      }
      if (parts == 1) {
        m.in_slot = true;
        m.got_ns = ns;
        *record = r;
        *size = used;
        return Next::kFrame;
      }
      if (part == 0 && m.joined.capacity < total) {
        uint8_t* grown = static_cast<uint8_t*>(realloc(m.joined.bytes, total));
        if (grown == nullptr) {
          *bad = true;
          *why = "the app cannot hold a frame this large (out of memory)";
          return Next::kStopped;
        }
        m.joined.bytes = grown;
        m.joined.capacity = total;
      }
      if (part == 0) m.joined_bytes = total;
      memcpy(m.joined.bytes + size_t(part) * kPartBytes, r, used);
      ++m.joined_parts;
      store(c.part_done, p + 1);  // release: the part is copied before its slot is free
      signal(c.app_signal);
      if (m.joined_parts == parts) {
        m.joined_parts = 0;
        m.in_slot = false;
        m.got_ns = ns;
        *record = m.joined.bytes;
        *size = total;
        return Next::kFrame;
      }
      continue;
    }
    if (ahead != 0) {
      *bad = true;
      *why = "part_seq is behind the parts read or more than the ring ahead of them";
      return Next::kStopped;
    }
    // The guest publishes nothing more until its ask is answered (ask_renderer below); once the
    // app asked it to stop, the stop ends the ask and the app waits for the end instead. It asks
    // only between frames, never between two parts of one.
    if (!stopped && m.joined_parts == 0 && renderer_ask_open(c) && load(c.app_request) != kStop)
      return Next::kAsk;
    if (stopped) return Next::kStopped;
    if (!wait(c.guest_signal, seen, c.wait_ms)) {
      store(c.app_timeouts, c.app_timeouts + 1);
      return Next::kTimeout;
    }
  }
}

// Frame `frame`, the `d`-th (1 and up) after the one next() returned last and before done() or
// after it, read where it lies: true when it is published whole in one slot. It takes nothing:
// next() returns it in its turn, at the same place when nothing between is in parts. The bytes
// stay until done() of that frame; next() checks them again, so a slot that does not hold what
// it should is left to it.
inline bool peek(const Map& m, uint32_t d, uint32_t frame, const uint8_t** record, uint32_t* size) {
  const Control& c = *m.control;
  if (d == 0 || m.joined_parts != 0) return false;
  // The slot of the frame next() returned, while it is held there, is part_done's.
  const uint32_t first = __atomic_load_n(&c.part_done, __ATOMIC_RELAXED);
  const uint32_t ahead = load(c.part_seq) - first;
  const uint32_t at = m.in_slot ? d : d - 1;
  if (ahead > kFrameSlots || at >= ahead) return false;
  // Every frame before it in the ring is whole in its slot: a frame in parts moves the rest.
  for (uint32_t i = m.in_slot ? 1 : 0; i <= at; ++i) {
    const uint8_t* s = slot(m, first + i);
    uint32_t seq, used, part, parts, total;
    memcpy(&seq, s, 4);
    memcpy(&used, s + 4, 4);
    memcpy(&part, s + 0x10, 4);
    memcpy(&parts, s + 0x14, 4);
    memcpy(&total, s + 0x18, 4);
    if (seq != frame - (at - i) || parts != 1 || part != 0 || total < 16 || total > kPartBytes ||
        used != total)
      return false;
    *record = s + kSlotHeaderBytes;
    *size = used;
  }
  return true;
}

// When the guest published frame `k` (CLOCK_MONOTONIC ns, SlotHeader::publish_ns of its last
// part), read between next()'s kFrame for k and done(m, k).
inline uint64_t published_ns(const Map& m, uint32_t k) {
  (void)k;
  return m.got_ns;
}

// The app has finished reading frame `k`: its slot is free again (a frame in parts gave its
// slots back as they were read).
inline void done(Map& m, uint32_t k) {
  if (m.in_slot) {
    store(m.control->part_done, __atomic_load_n(&m.control->part_done, __ATOMIC_RELAXED) + 1);
    m.in_slot = false;
  }
  store(m.control->frame_done, k + 1);
  signal(m.control->app_signal);
}

// The app asks the guest to end; the guest sees it at its next publish or wait, the audio
// ring's wait too (its own futex word, so it is bumped as well).
inline void request_stop(Map& m) {
  store(m.control->app_request, kStop);
  signal(m.control->app_signal);
  signal(m.control->audio_signal);
}

// --- the guest --------------------------------------------------------------------------------
// Opens and maps the file the app created, refusing one whose identity or sizes are not this
// header's (two builds from different headers stop at start instead of corrupting frames), or
// whose first frame is not `first_frame`, the guest's own (0, or a loaded state's).
inline bool attach(const char* path, Map* m, const char** why, uint32_t first_frame = 0) {
  *why = "cannot open the boundary file";
  m->fd = open(path, O_RDWR | O_CLOEXEC);
  if (m->fd < 0) return false;
  struct stat st;
  *why = "the boundary file is not the size this build expects";
  if (fstat(m->fd, &st) != 0 || uint64_t(st.st_size) != kFileBytes) return false;
  *why = "cannot map the boundary file";
  void* p = mmap(nullptr, kFileBytes, PROT_READ | PROT_WRITE, MAP_SHARED, m->fd, 0);
  if (p == MAP_FAILED) return false;
  m->base = static_cast<uint8_t*>(p);
  m->control = reinterpret_cast<Control*>(p);
  const Control& c = *m->control;
  *why = "the boundary file's identity or sizes are not this build's";
  if (!(load(c.magic) == kMagic && c.layout_version == kLayoutVersion &&
        c.file_bytes == kFileBytes && c.frame_slots == kFrameSlots &&
        c.frame_slot_bytes == kFrameSlotBytes && c.wait_ms != 0 &&
        c.audio_ring_frames == kAudioRingFrames && c.audio_frame_samples == kAudioFrameSamples &&
        c.audio_rate == kAudioRate && c.audio_high_water >= 1 &&
        c.audio_high_water <= kAudioRingFrames && c.audio_consumer <= 1))
    return false;
  *why = "the app expects another first frame than this guest's (a loaded state's, or 0)";
  return c.first_frame == first_frame && load(c.frame_seq) == first_frame;
}

// True once the app's exclusive lock is gone: the app has died (above, "Liveness").
inline bool app_gone(const Map& m) { return flock(m.fd, LOCK_SH | LOCK_NB) == 0; }

inline void set_state(Map& m, uint32_t state, int32_t code) {
  if (state == kStopped) m.control->exit_code = code;
  store(m.control->run_state, state);
  signal(m.control->guest_signal);
}

enum class Publish { kOk, kStop, kGone };

// The slot header and the counters of part `i` of the `parts` of frame k (`n` of the record's
// `size` bytes), whose bytes already lie in the next slot. The guest's, once it knows that slot
// free.
inline void publish_part(Map& m, uint32_t k, uint32_t i, uint32_t parts, uint32_t n, uint32_t size) {
  Control& c = *m.control;
  const uint32_t p = __atomic_load_n(&c.part_seq, __ATOMIC_RELAXED);  // the guest's own word
  SlotHeader* h = reinterpret_cast<SlotHeader*>(slot(m, p));
  h->seq = k;
  h->bytes_used = n;
  h->part = i;
  h->parts = parts;
  h->frame_bytes = size;
  // The time it becomes readable, after the bytes and any wait for a free slot.
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  h->publish_ns = uint64_t(now.tv_sec) * 1000000000ull + uint64_t(now.tv_nsec);
  if (i + 1 == parts) store(c.frame_seq, k + 1);   // before the last part's count ("Parts")
  store(c.part_seq, p + 1);  // release: the slot's bytes are visible before the count
  signal(c.guest_signal);
}

// Publishes frame k (the frame record `record` of `size` bytes, k frames published before it), in
// parts when it is larger than a slot ("Parts" above). While the ring is full it waits for the app
// (back-pressure: the guest waits on it only when the ring is full, which paces a guest that runs
// ahead); kStop when the app asked the guest to end, kGone when a wait timed out and the app has
// died. Those end the publish before the next part: a frame cut there is never counted in
// frame_seq, and the app does not return it.
inline Publish publish(Map& m, uint32_t k, const void* record, uint32_t size) {
  Control& c = *m.control;
  const uint8_t* bytes = static_cast<const uint8_t*>(record);
  const uint32_t parts = size == 0 ? 1 : (size - 1) / kPartBytes + 1;
  for (uint32_t i = 0; i < parts; ++i) {
    const uint32_t p = __atomic_load_n(&c.part_seq, __ATOMIC_RELAXED);  // the guest's own word
    for (;;) {
      const uint32_t seen = load(c.app_signal);
      if (load(c.app_request) == kStop) return Publish::kStop;
      if (p - load(c.part_done) < kFrameSlots) break;
      if (!wait(c.app_signal, seen, c.wait_ms)) {
        store(c.guest_timeouts, c.guest_timeouts + 1);
        if (app_gone(m)) return Publish::kGone;
      }
    }
    const uint32_t at = i * kPartBytes, n = i + 1 < parts ? kPartBytes : size - at;
    memcpy(slot(m, p) + kSlotHeaderBytes, bytes + at, n);
    publish_part(m, k, i, parts, n, size);
  }
  return Publish::kOk;
}

// --- a record built in its slot ----------------------------------------------------------------
// The guest builds a frame's record where it will be read, when it can: in the slot its publish
// takes, so that publishing copies nothing.

// The room for a part's bytes (kPartBytes) in the slot the next publish takes, when that slot is
// free now; else nullptr. Never waits. The guest alone writes part_seq and the app alone
// part_done, which only grows: a slot seen free stays free until the guest publishes into it. The
// app reads no slot part_seq does not cover (next(), peek()), so it never sees what is built
// there. The load of part_done is an acquire, as in publish(): the app's reads of the slot are
// over before the guest writes it.
inline uint8_t* free_slot(const Map& m) {
  const Control& c = *m.control;
  const uint32_t p = __atomic_load_n(&c.part_seq, __ATOMIC_RELAXED);  // the guest's own word
  if (p - load(c.part_done) >= kFrameSlots) return nullptr;
  return slot(m, p) + kSlotHeaderBytes;
}

// Publishes frame k, whose record of `size` bytes (at most kPartBytes) was built at free_slot()'s
// address. Nothing was published since, so the slot is still the next one and free: no wait.
// kStop, and nothing published, when the app asked the guest to end, as publish().
inline Publish publish_in_slot(Map& m, uint32_t k, uint32_t size) {
  if (load(m.control->app_request) == kStop) return Publish::kStop;
  publish_part(m, k, 0, 1, size, size);
  return Publish::kOk;
}

// The guest's frame record while it is built: in the next slot when that is free at the record's
// start and the record stays within one part, else in a buffer of the guest's own (published by
// publish()). The buffer is kept from frame to frame and ends with the process.
struct Record {
  uint8_t* data = nullptr;  // the record: in the slot, or `own`
  uint32_t used = 0;        // its bytes so far
  uint32_t room = 0;        // what `data` holds
  bool in_slot = false;
  uint8_t* own = nullptr;
  uint32_t own_bytes = 0;
};

// Begins an empty record; `m` may be unattached (no --boundary): the buffer then.
inline void record_begin(const Map& m, Record& r) {
  uint8_t* s = m.control != nullptr ? free_slot(m) : nullptr;
  r.in_slot = s != nullptr;
  r.data = r.in_slot ? s : r.own;
  r.room = r.in_slot ? kPartBytes : r.own_bytes;
  r.used = 0;
}

// Appends `size` bytes; nullptr, or why it cannot. A record that outgrows its slot moves to the
// buffer, what was built so far first; the slot is then written again by publish(), as the first
// of the frame's parts.
inline const char* record_put(Record& r, const void* bytes, uint32_t size) {
  if (size > r.room - r.used) {
    const uint64_t need = uint64_t(r.used) + size;
    if (need > r.own_bytes) {
      uint32_t want = r.own_bytes == 0 ? 0x10000 : r.own_bytes;
      while (want < need) {
        if (want > 0x80000000u) return "a frame record is larger than 2 GiB";
        want *= 2;
      }
      uint8_t* grown = static_cast<uint8_t*>(realloc(r.own, want));
      if (grown == nullptr) return "out of memory";
      r.own = grown;
      r.own_bytes = want;
    }
    if (r.in_slot) memcpy(r.own, r.data, r.used);
    r.in_slot = false;
    r.data = r.own;
    r.room = r.own_bytes;
  }
  memcpy(r.data + r.used, bytes, size);
  r.used += size;
  return nullptr;
}

// Publishes the record as frame k: in place, or as publish() does with the buffer. The record is
// empty afterwards, so that nothing is appended to a slot the app may be reading.
inline Publish record_publish(Map& m, uint32_t k, Record& r) {
  const Publish published =
      r.in_slot ? publish_in_slot(m, k, r.used) : publish(m, k, r.data, r.used);
  r.in_slot = false;
  r.data = r.own;
  r.room = r.own_bytes;
  r.used = 0;
  return published;
}

// --- audio ------------------------------------------------------------------------------------
// One producer, the guest, at each audio frame it raises (an idle: no guest thread runs), and one
// consumer, the app's audio thread. The guest writes entry audio_written % kAudioRingFrames and
// then stores audio_written + 1 (release); the app loads audio_written (acquire), copies the
// unread entries, stores audio_read (release) and bumps audio_signal. So an entry's bytes are
// written before the app can see them counted, and read before the guest can see them free: no
// frame is ever read while it is written (the frame queue's rule; acquire and release as in
// load()/store() above). The app never waits (its callback must not block) and the guest never
// wakes it: the app reads at its own rate.
//
// Back-pressure: with audio_consumer set, the guest writes while fewer
// than audio_high_water frames are unread and waits on audio_signal while that many are, so the
// app's reading paces the game in real time. A wait ends by the app's read, its stop request
// (request_stop bumps audio_signal too) or wait_ms. A timeout is counted (audio_timeouts) and
// the app's lock checked: the app gone, the guest ends as at the frame queue. The app alive but
// not reading (its audio stalled) must not stall the game for ever, nor make every audio frame
// cost wait_ms: after one timeout the guest drops each new frame at once, counted
// (audio_dropped), for as long as audio_read stays where the timeout found it, and waits again
// once the app has read. The newest frame is the one dropped, not the oldest unread: the app may
// be copying the oldest at that moment, and only the drop keeps every entry with one writer at a
// time. A design decision.
inline int16_t* audio_entry(const Map& m, uint32_t n) {
  return reinterpret_cast<int16_t*>(m.base + kAudioRingOffset + (n % kAudioRingFrames) * kAudioFrameBytes);
}

// The app: copies up to `max` unread audio frames (2 x kAudioFrameSamples s16 each, left, right)
// into `out`, oldest first, frees them for the guest and returns how many; never waits. *bad, and
// 0, when audio_written is behind audio_read or more than the ring ahead of it (a broken
// protocol).
inline uint32_t read_audio(Map& m, int16_t* out, uint32_t max, bool* bad) {
  Control& c = *m.control;
  const uint32_t r = __atomic_load_n(&c.audio_read, __ATOMIC_RELAXED);   // the app's own word
  const uint32_t unread = load(c.audio_written) - r;   // differences: a wrap does no harm
  *bad = unread > kAudioRingFrames;
  if (*bad || unread == 0 || max == 0) return 0;
  const uint32_t n = unread < max ? unread : max;
  for (uint32_t i = 0; i < n; ++i)
    memcpy(out + i * 2 * kAudioFrameSamples, audio_entry(m, r + i), kAudioFrameBytes);
  store(c.audio_read, r + n);   // release: the copies are done before the guest may reuse them
  signal(c.audio_signal);
  return n;
}

// The guest's state between audio frames: whether a wait has timed out with the app alive, and
// the audio_read it found then (above: drop while it stays there).
struct AudioWriter {
  bool stalled = false;
  uint32_t stalled_read = 0;
};

enum class Audio { kWritten, kDropped, kStop, kGone, kBad };

// The guest, once per audio frame, when audio_consumer is set: writes `frame` (2 x
// kAudioFrameSamples s16) into the next entry, waiting while audio_high_water frames are unread
// (above). kDropped: not written, the app is stalled (counted); kStop: the app asked the guest to
// end; kGone: a wait timed out and the app has died; kBad: audio_read is ahead of audio_written or
// more than the ring behind it. Nothing is written in those cases.
inline Audio write_audio(Map& m, AudioWriter& w, const int16_t* frame) {
  Control& c = *m.control;
  const uint32_t n = __atomic_load_n(&c.audio_written, __ATOMIC_RELAXED);   // the guest's own
  for (;;) {
    const uint32_t seen = load(c.audio_signal);
    if (load(c.app_request) == kStop) return Audio::kStop;
    const uint32_t r = load(c.audio_read);
    if (n - r > kAudioRingFrames) return Audio::kBad;
    if (n - r < c.audio_high_water) break;
    if (w.stalled && r == w.stalled_read) {
      store(c.audio_dropped, c.audio_dropped + 1);
      return Audio::kDropped;
    }
    w.stalled = false;
    if (!wait(c.audio_signal, seen, c.wait_ms)) {
      store(c.audio_timeouts, c.audio_timeouts + 1);
      if (app_gone(m)) return Audio::kGone;
      w.stalled = true;   // the next pass drops this frame unless the app has read meanwhile
      w.stalled_read = r;
    }
  }
  w.stalled = false;
  memcpy(audio_entry(m, n), frame, kAudioFrameBytes);
  store(c.audio_written, n + 1);   // release: the entry's bytes are visible before the count
  return Audio::kWritten;
}

}  // namespace boundary

#endif  // RUNTIME_SHARED_BOUNDARY_H
