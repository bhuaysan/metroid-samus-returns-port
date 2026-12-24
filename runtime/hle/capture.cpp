// --capture DIR records what the game hands to the GPU, frame by frame, for pica-replay:
// capture.bin ("PICACAP", version 1) holds frame records ("FRAM"); index.bin ("PICAIDX",
// version 1) holds one entry per frame. --boundary PATH publishes each finished frame record
// into the frame queue of the boundary file the app created (runtime/shared/boundary.h); the
// record is built by the same code whether it goes to capture.bin, to a slot, or to both, and
// where it can, straight in its slot (boundary.h, "a record built in its slot").
// While the ring is full the guest waits for the app (back-pressure). The app asking to stop
// ends the run with "guest: END the app asked to stop after <n> frames" (exit 5); the app found
// gone at a wait's timeout (its lock released) ends it with "guest: END the app is gone after
// <n> frames" (exit 6); a frame larger than a slot goes in parts (boundary.h, "Parts"). Every
// end of the process is written to the control page (run_state, exit_code). Without --capture and
// --boundary every function here returns at once and nothing else in the process changes.
//
// What the GPU can read is VRAM and the linear heap. VRAM is written only by GSP's RequestDMA
// and MemoryFill (both recorded), so its records rebuild it from zeros. Linear-heap bytes are
// recorded by comparing the heap with a copy of what the recording holds: the 32-byte blocks that
// differ, before every GX command that reads memory, and at the end of a frame in which the game
// flushed from the CPU's data cache (FlushDataCache calls svcFlushProcessDataCache with the given
// handle, address and size, 3dbrew "GSPGPU:FlushDataCache",
// https://www.3dbrew.org/wiki/GSPGPU:FlushDataCache, listed in docs/reference/SOURCES.md), since
// a screen may be shown from what it flushed (capture_flush). Only the pages written since their
// last compare are compared (write tracking, below). The buffers of GX FlushCacheRegions, which
// calls svcFlushProcessDataCache for each (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory), are recorded whole, and so is a flushed range
// outside the linear heap. Nothing here decodes a PICA200 register.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../guest/guest.h"
#include "../guest/ranges.h"
#include "../shared/boundary.h"
#include "capture_blocks.h"
#include "capture_predict.h"
#include "capture_shape.h"
#include "ipc.h"
#include "svc_handlers.h"

namespace {

// The two files, their headers and the record types.
constexpr uint32_t kVersion = 1;
constexpr uint32_t kFrameMagic = 0x4D415246;   // "FRAM"
constexpr uint32_t kRecordGx = 1, kRecordList = 2, kRecordMemory = 3, kRecordFbInfo = 4,
                   kRecordFbLoad = 5;
constexpr uint32_t kFbInfoBytes = 0x80;   // client 0's top (+0x200) and bottom (+0x240) blocks

FILE* g_data = nullptr;    // DIR/capture.bin
FILE* g_index = nullptr;   // DIR/index.bin
boundary::Map g_boundary;  // --boundary: the mapped file, while frames go there
bool g_on = false;         // either is open: frame records are built
bool g_exiting = false;    // at_exit is running: a publish must not call exit() again
bool g_frame_ended = false;  // the boundary ended the run after the last frame was ended
int g_exit_code = -1;      // the code the process exits with, once capture_exit_code() named it
uint64_t g_offset = 0;       // where the next frame record starts in capture.bin
uint32_t g_frame = 0;        // the frame being recorded: VBlank pairs raised before it
// The frame record being built, header then its records: with --boundary in the ring's next slot
// when that is free, else in a buffer (boundary.h, Record). --capture writes it from there.
boundary::Record g_record;
uint32_t g_records = 0;

// --measure N: the guest's own frame time split into stages, as a mean per frame over each N
// frames, on one line "guest: MEASURE ..." (stderr). Off (0) by default: the times differ run to
// run and every other line of the log must not. The stages (ns, summed over the window): the
// compare of the linear heap with what the recording holds (record_changes without the copies it
// makes), the copies into the frame record (lists, memory ranges, framebuffer info), the writes
// of capture.bin, the wait for a free frame slot of the ring and the publish into it (the boundary
// stages, zero without --boundary; the publish copies nothing when the record was built in the
// slot, whose writes are then the copies'). The rest of the frame's wall time is the game's code
// and every other service call. Two parts of that rest are named on the line's end, "in the
// game": the DSP's audio frames, as ms per frame, and the write tracking's fault handler
// (on_sigsegv), as the faults it let through and their time in us, both summed over the block
// ("over the block": the per-frame "write faults" before is their mean).
// Two more lines per block (issue #326): "MEASURE reads", the FSFile Reads of the block (count,
// bytes, their pread time, the time of capture_will_write before them), and "MEASURE longest
// frame", the same parts of the block's longest frame.
uint32_t g_measure = 0;       // N, 0 while off
uint64_t g_measure_at = 0;    // when the window began (0: at the next frame boundary)
uint32_t g_measure_from = 0;  // its first frame
enum Stage { kCompare, kCopy, kFile, kWait, kSlot, kStages };
uint64_t g_stage[kStages] = {};
uint64_t g_pages = 0, g_commands = 0, g_bytes = 0, g_faults = 0;   // summed over the window (faults: at its start)
uint64_t g_flush_pages = 0;            // 0 since a flush compares nothing (the line keeps the field)
uint64_t g_dsp_ns = 0;                 // the audio frames' time in the window
uint64_t g_dsp_t0 = 0, g_dsp_wait0 = 0;  // the audio frame running: its start, the wait stage then
uint64_t g_fault_ns_from = 0;          // g_fault_ns at the window's start
// What the MEASURE lines name of one span: its wall time and parts (ns), the FSFile Reads in it.
struct Parts {
  uint64_t wall = 0, stage[kStages] = {}, dsp = 0, fault = 0, read = 0, will = 0, reads = 0,
           read_bytes = 0;
};
Parts g_read;                  // FSFile Reads over the run (read, will, reads, read_bytes)
Parts g_read_from;             // g_read at the window's start
Parts g_at_frame;              // the sums at the frame's start (wall: the clock then)
Parts g_longest;               // the window's longest frame
uint32_t g_longest_frame = 0;

uint64_t now_ns() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}
uint64_t stage_start() { return g_measure != 0 ? now_ns() : 0; }
// Adds the time since t0 to a stage while --measure is on; returns now (0 while off).
uint64_t stage_add(Stage s, uint64_t t0) {
  if (g_measure == 0) return 0;
  const uint64_t t = now_ns();
  g_stage[s] += t - t0;
  return t;
}

// The linear heap as a replay of the recording has it so far: zeros at the start, like the heap
// (fresh anonymous memory, svc_memory.cpp), and every MEMORY record inside the heap is copied
// here too. g_shadow[i] is the byte at kLinear + i; g_shadow_size grows with the heap.
// This title's LINEAR memory is 0x30000000-0x38000000 (docs/titles/msr.md sections 4 and 8;
// 3dbrew "Memory Management", https://www.3dbrew.org/wiki/Memory_Management).
constexpr uint32_t kLinear = 0x30000000, kLinearEnd = 0x38000000;
// The heap is compared page by page, each page in one pass that finds its changed 32-byte blocks
// (capture_blocks.h): a run of changed blocks is one record. A record costs 16 bytes of header, so
// a block of 32 keeps the overhead of a lone changed block at a third, where a whole page would
// record 4 KiB for small vertex buffers.
constexpr uint32_t kPage = capture_blocks::kPage, kBlock = capture_blocks::kBlock;
// Aligned to a cache line, so that its blocks are aligned as the heap's are (capture_blocks.h).
constexpr size_t kShadowAlign = 64;
uint8_t* g_shadow = nullptr;
uint32_t g_shadow_size = 0;

// Write tracking: which pages of the linear heap may differ from the shadow, so that a compare
// reads those pages only, not the whole heap before every GX command. A page that a compare left
// equal to the shadow is made read-only (mprotect); the first write to it raises SIGSEGV, and
// the handler makes it writable again and marks it dirty: only dirty pages are compared at the
// next command, and every other page still equals the shadow. Invariant, for each page below
// g_seen_end: guarded (read-only, equal to the shadow), or dirty (compared at the next command; a
// read-only commit stays dirty), or freed (not guest memory; never compared again, as the full
// compare skipped it: a freed linear range is never committed again, since svc_memory.cpp hands
// linear memory out upwards). Writes that do not fault: the kernel's own, into a system call's
// buffer (a failed user copy returns EFAULT instead of faulting); the one such call into guest
// memory is FSFile Read's pread, which calls capture_will_write first. The fault-ahead, the
// bridged re-guard, the predicted pages and the pages left open (below) keep this invariant: a
// page unguarded ahead of a fault or as predicted is dirty, one left open stays dirty, a freed or
// not-writable page is never unguarded, and a bridged re-guard never makes a dirty or a freed
// page read-only. The store runs again after the handler returns.
constexpr uint32_t kPages = (kLinearEnd - kLinear) / kPage;
bool g_flushed = false;   // a flush inside the linear heap since the last record_changes()
uint32_t g_dirty[kPages / 32];     // bit i: page i may differ from the shadow (compare it)
uint32_t g_guarded[kPages / 32];   // bit i: page i is read-only here and equals the shadow
uint8_t g_history[kPages];         // page i's last 8 compares: bit k set if it was written then
uint32_t g_faulted[kPages / 32];   // bit i: a write to page i faulted since its last compare
uint32_t g_seen_end = kLinear;     // the pages below were handed to the tracking, dirty at first
struct sigaction g_old_segv;       // the action before ours, for a fault that is not ours
volatile uint32_t g_fault_count = 0;   // tracked writes let through (--measure)
// The handler's time for those writes, with --measure (ns). Written by the handler only, read by
// measure_frame(); one guest thread runs at a time and the handler runs on it, so the two never
// overlap (a 64-bit store is two on this CPU).
volatile uint64_t g_fault_ns = 0;

// With --measure the shape of the faults and of the re-guard, summed over the run; all of it is
// touched only while g_measure != 0 (no clock for it in the handler, one load and a branch
// otherwise). A "frame" is the span between two capture_frame calls. g_seen_now bit i: page i
// faulted in this frame; g_seen_prev: in the last.
struct FaultShape {
  uint64_t distinct = 0;     // first fault of a page in a frame
  uint64_t refault = 0;      // a fault on a page that already faulted in the same frame
  uint64_t hot = 0;          // distinct pages that had also faulted in the previous frame
  uint64_t adjacent = 0;     // distinct pages whose neighbour page had faulted in the frame
  uint64_t guards = 0;       // re-guard mprotect calls (guard())
  uint64_t guard_pages = 0;  // the pages they covered
  uint64_t guard_multi = 0;  // calls that covered a run of more than one page
  uint64_t guard_bridge = 0; // calls starting within kBridge pages after the compare's previous call
                             // over pages that are all guarded: one call could have covered both
  uint64_t guard_ns = 0;     // their time (the mprotect only)
};
FaultShape g_shape, g_shape_from;   // g_shape_from: at the window's start
uint32_t g_seen_now[kPages / 32], g_seen_prev[kPages / 32];
uint32_t g_guard_last_to = 0;   // the page after the previous guard() call of this compare, 0: none
constexpr uint32_t kBridge = 8;

// With --measure the parts of the compare (issue #331), summed over the run: the line "MEASURE
// compare". Times in ns. A clock around each stage only; a page's compare is timed in every
// kSampled-th pass, so that the clock does not add to the other passes. An "open run" is a
// stretch of pages that are not read-only yet inside one re-guard call: the kernel changes those.
struct CompareShape {
  uint64_t passes = 0, total_ns = 0, open_ns = 0;
  uint64_t open_runs = 0, open_pages = 0;        // of the re-guard calls
  uint64_t predict_calls = 0, predict_pages = 0; // open_predicted's mprotect calls
  uint64_t sampled_pages = 0, sampled_ns = 0;    // capture_blocks::changed in the sampled passes
};
CompareShape g_cmp, g_cmp_from;
constexpr uint32_t kSampled = 7;   // not a divisor of a frame's compares (33 or 1, issue #309)

bool g_track = false;   // --lever kLeverTrack: capture_shape.h counts

bool bit(const uint32_t* set, uint32_t i) { return ((set[i >> 5] >> (i & 31)) & 1u) != 0; }
void bit_set(uint32_t* set, uint32_t i) { set[i >> 5] |= 1u << (i & 31); }
void bit_clear(uint32_t* set, uint32_t i) { set[i >> 5] &= ~(1u << (i & 31)); }

// The write-fault path, the records unchanged. Measured on the RG DS in play (issue #295, --lever
// 256): a write fault costs about 50 us (the trap and the signal about 20, the mprotect that lets
// the write through about 30), comparing a 4 KiB page about 4 to 6 us, and an mprotect costs about
// the same for one page or thirty. So a fault opens the pages that are likely to be written soon,
// and no others: a page opened and not written costs a compare.
// (a) Fault ahead: the handler unguards the faulting page and, in the same mprotect call, the
//     pages after it up to the last one, at most kAhead pages on, that was written at one of its
//     last 8 compares (g_history), each guarded and writable guest memory; it stops at kGap pages
//     in a row that were not, and marks all it unguards dirty: a page unguarded ahead is compared
//     at the next command like a written one, and one the game did not write compares equal and
//     makes no record. A page was written at a compare if it differed from the shadow or a write
//     to it faulted (a game that writes the same bytes again is found by the fault only).
// (b) Bridged re-guard: the compare's guard() call covers the gap between two runs, however wide,
//     when every page of the gap is guarded, not dirty and writable guest memory:
//     mprotect(PROT_READ) of a page that is already read-only changes nothing for it (the kernel
//     skips a mapping whose protection is already that), so one call replaces two. A freed page
//     (PROT_NONE, svc_memory.cpp) keeps a stale guard bit, hence the writable check: a bridge never
//     makes a freed or a dirty page read-only. Measured as above: an mprotect to read-only costs
//     37-45 us a call, and bridging only gaps of up to 8 pages made 43 such calls a guest frame.
// ASSUMPTION (a): the game writes the pages it wrote before again, in buffers it fills upwards;
// flips if the pages compared a frame grow far beyond the pages changed, or the faults rise.
// kAhead and kGap, chosen with (a) and (b) alone (before (c) and (d) below, and not measured
// again with them), on the host from a savestate in play (issue #295), guest frames 4907-5506,
// the faults and pages compared a frame: 8 ahead whatever was written 83 and 607; history with
// 8/0 107 and 185, 16/2 91 and 234, 16/8 80 and 306, 32/8 78 and 322, 32/16 74 and 372, 64/16
// 72 and 394.
constexpr uint32_t kAhead = 32, kGap = 8;
// (c) and (d), issue #309: a fault that does not happen is worth more than a cheap one. A frame's
// faults are on pages of 2 frames before, so (a), which looks back 8 compares of a page, cannot
// foresee the first of a run. On the RG DS in play with (a) and (b) alone (frames 10001-11600):
// 82 to 88 faults a frame, about 40 us each in the handler, 65 to 72 distinct pages, 17
// re-faults.
// (c) Predicted pages (capture_predict.h) are opened right after a compare, in one call for
//     each run of them; a run goes over up to kJoin pages not on the list, since a page opened
//     and not written costs a compare (5-7 us) and a call of its own about 30 us.
// (d) A page written at kOften of its last 8 compares is not guarded again: it stays dirty and
//     is compared at every command. These are the pages that fault again and again in a frame.
// ASSUMPTION (c): the game fills its buffers in turn, two of them, at the same compares of a
// frame; flips if the faults rise toward those of (a) and (b) alone.
// kJoin, kOften and the predictor's kCredit: chosen by a model of these costs run over traces of
// a recorded play on the host (issue #309). On the RG DS (frames 10001-11400 without
// 10901-11100) they took the faults from 85 to 21 a frame.
// (a) to (d) keep the invariant of the write tracking (below): every page below g_seen_end is
// guarded, dirty or freed.
constexpr uint32_t kJoin = 4, kOften = 7;
capture_predict::Predictor g_predict;
// GUEST_TEST_CAPTURE_PREDICT=off: neither (c) nor (d), for the tests that count the faults and
// calls of (a) and (b) alone.
bool g_no_predict = false;

// Pages [i, i + n) (all guarded) become writable and dirty in one call; false if mprotect refused.
bool unguard_run(uint32_t i, uint32_t n) {
  const uint32_t page = kLinear + i * kPage;
  const uint64_t t0 = g_track ? now_ns() : 0;
  if (mprotect(reinterpret_cast<void*>(page), n * kPage, PROT_READ | PROT_WRITE) != 0) return false;
  if (g_track) capture_shape::protect(i, n, false, now_ns() - t0);
  for (uint32_t k = i; k < i + n; ++k) {
    bit_clear(g_guarded, k);
    bit_set(g_dirty, k);
  }
  return true;
}
// A guarded page becomes writable and dirty; false if mprotect refused.
bool unguard(uint32_t i) { return unguard_run(i, 1); }

// (a): the number of pages to unguard for a fault on guarded page i.
uint32_t ahead_run(uint32_t i) {
  uint32_t n = 1;
  for (uint32_t k = 1; k <= kAhead && i + k < kPages && bit(g_guarded, i + k) &&
                       guest_range_writable(kLinear + (i + k) * kPage, kPage);
       ++k) {
    if (g_history[i + k] != 0)
      n = k + 1;
    else if (k - (n - 1) >= kGap)
      break;
  }
  return n;
}

// SIGSEGV: a write to a guarded page is let through once (the instruction runs again when the
// handler returns); every other fault goes to the action that was there before, by restoring it
// and returning: the instruction faults again under it, so a write to memory the game may only
// read (VRAM, HID's block, a freed page) still ends the process as without --capture (exit 139).
// A page the game freed is no longer writable guest memory: its stale guard bit does not let a
// write through. Runs on the thread's signal stack (SA_ONSTACK; each guest thread has one,
// trap.cpp, threads.cpp); only one guest thread runs at a time.
// With --measure the handler times itself, from its start to the page let through;
// clock_gettime is safe in a signal handler and errno is saved and restored around it. Without
// --measure the cost is one load of g_measure and a branch, twice per fault; no clock is read.
// The FPSCR and d0-d15 the store faulted with come back from the signal frame at sigreturn
// (tests/guest/f_measure_fault.c checks them around a fault with --measure on).
void on_sigsegv(int, siginfo_t* info, void*) {
  const int saved = errno;
  const uint64_t t0 = g_measure != 0 || g_track ? now_ns() : 0;
  const uint32_t addr = uint32_t(reinterpret_cast<uintptr_t>(info->si_addr));
  // A signal that was sent (kill, tgkill: si_code <= 0) is no fault of ours, whatever si_addr
  // holds: hand it on below, raised again under the old action, not run as a tracked write.
  const bool sent = info->si_code <= 0;
  if (!sent && addr >= kLinear && addr < kLinearEnd) {
    const uint32_t i = (addr - kLinear) / kPage;
    if (bit(g_guarded, i) && guest_range_writable(kLinear + i * kPage, kPage) &&
        unguard_run(i, ahead_run(i))) {
      bit_set(g_faulted, i);
      g_fault_count = g_fault_count + 1;
      if (g_track) capture_shape::fault(i, now_ns() - t0);
      if (g_measure != 0) {
        if (bit(g_seen_now, i)) {
          ++g_shape.refault;
        } else {
          bit_set(g_seen_now, i);
          ++g_shape.distinct;
          if (bit(g_seen_prev, i)) ++g_shape.hot;
          if ((i > 0 && bit(g_seen_now, i - 1)) || (i + 1 < kPages && bit(g_seen_now, i + 1)))
            ++g_shape.adjacent;
        }
        g_fault_ns = g_fault_ns + (now_ns() - t0);
      }
      errno = saved;
      return;
    }
  }
  sigaction(SIGSEGV, &g_old_segv, nullptr);
  // A sent signal does not fault again on return: raise it under the restored action (pending
  // while this handler runs, delivered at its return). raise is safe in a signal handler.
  if (sent) raise(SIGSEGV);
  errno = saved;
}

void tracking_start() {
  struct sigaction sa{};
  sa.sa_sigaction = on_sigsegv;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&sa.sa_mask);
  if (sigaction(SIGSEGV, &sa, &g_old_segv) != 0) {
    fprintf(stderr, "guest: FAIL capture: cannot install the write tracking\n");
    svc_kept_flush();   // _exit runs no atexit handler: --boundary's kept svc lines now (svc.cpp)
    _exit(2);
  }
}

[[noreturn]] void fail(const char* what) {
  // _exit: this also runs from the atexit handler, where exit() must not be called again.
  fprintf(stderr, "guest: FAIL capture: %s\n", what);
  svc_kept_flush();   // as in tracking_start
  _exit(2);
}

void put(const void* bytes, uint32_t size) {
  const uint64_t t0 = stage_start();
  const char* why = boundary::record_put(g_record, bytes, size);
  if (why != nullptr) fail(why);
  stage_add(kCopy, t0);
}

void put_u32(uint32_t value) { put(&value, 4); }

// A record: type, size in bytes (header included, a multiple of 4), then its payload.
void record(uint32_t type, uint32_t payload) {
  put_u32(type);
  put_u32(8 + payload);
  ++g_records;
}

void frame_begin() {
  boundary::record_begin(g_boundary, g_record);
  g_records = 0;
  put_u32(kFrameMagic);
  put_u32(g_frame);
  put_u32(0);   // the record's size and number of records, filled in by frame_end
  put_u32(0);
}

void fbinfo() {
  static const uint8_t zeros[kFbInfoBytes] = {};
  const uint8_t* info = gsp_framebuffer_info();
  record(kRecordFbInfo, kFbInfoBytes);
  put(info != nullptr ? info : zeros, kFbInfoBytes);
}

// The boundary's end of this run: the line, the control page, and (outside at_exit) the exit.
// ended: whether the frame being recorded was ended before the run ended (a publish); at_exit
// ends it otherwise.
void boundary_end(int code, const char* line, bool ended = true) {
  fprintf(stderr, "%s\n", line);
  if (!g_exiting) g_exit_code = code;   // in at_exit the process ends with the code it has
  boundary::set_state(g_boundary, boundary::kStopped, g_exit_code);
  g_boundary.control = nullptr;   // nothing more is published
  // The frame was ended (and recorded) before the publish that ended the run: at_exit must not
  // end it a second time, or it would be recorded twice and pica-replay would refuse it.
  g_frame_ended = ended;
  if (!g_exiting) exit(code);
}

// --boundary: the finished frame record published (boundary.h, record_publish()): in place when it
// was built in its slot, else copied into the next one.
void publish() {
  if (g_boundary.control == nullptr) return;
  char line[160];
  uint64_t t0 = stage_start();
  if (g_measure != 0) {
    // The wait for a free slot apart from the copy into it: publish()'s own wait, run here first
    // (one wait at most per try, as there); publish() then finds the slot free, or the stop, or
    // after its own timeout the app gone, and says so as without --measure.
    boundary::Control& c = *g_boundary.control;
    for (;;) {
      const uint32_t seen = boundary::load(c.app_signal);
      if (boundary::load(c.app_request) == boundary::kStop ||
          boundary::load(c.part_seq) - boundary::load(c.part_done) < boundary::kFrameSlots ||
          !boundary::wait(c.app_signal, seen, c.wait_ms))
        break;
    }
    t0 = stage_add(kWait, t0);
  }
  const boundary::Publish published = boundary::record_publish(g_boundary, g_frame, g_record);
  stage_add(kSlot, t0);
  switch (published) {
    case boundary::Publish::kOk:
      return;
    case boundary::Publish::kStop:
      snprintf(line, sizeof line, "guest: END the app asked to stop after %u frames", g_frame);
      return boundary_end(5, line);
    case boundary::Publish::kGone:
      snprintf(line, sizeof line, "guest: END the app is gone after %u frames", g_frame);
      return boundary_end(6, line);
  }
}

void record_changes();

// The frame record ends with the framebuffer info as it is now; it goes to capture.bin and its
// entry to index.bin, and both are flushed, so a run that is killed leaves whole frames. In front
// of the framebuffer info: what changed, if the game flushed after the frame's last compare
// (capture_flush).
void frame_end() {
  if (g_flushed) record_changes();
  fbinfo();
  const uint32_t used = g_record.used;
  memcpy(g_record.data + 8, &used, 4);
  memcpy(g_record.data + 12, &g_records, 4);
  g_bytes += used;
  if (g_data != nullptr) {
    const uint64_t t0 = stage_start();
    const uint32_t entry[4] = {g_frame, used, uint32_t(g_offset), uint32_t(g_offset >> 32)};
    if (fwrite(g_record.data, 1, used, g_data) != used || fwrite(entry, 4, 4, g_index) != 4 ||
        fflush(g_data) != 0 || fflush(g_index) != 0)
      fail("cannot write the recording");
    g_offset += used;
    stage_add(kFile, t0);
  }
  publish();
}

// --measure: a frame whose game time (its wall time less the stages above) reaches kStallNs
// prints "guest: STALL frame <f> game <ms> ms of <ms> | in it: save <ms> dsp <ms> write-fault
// handler <ms> | process: <n> voluntary switches, <n> involuntary, <n> major faults, <n> minor,
// user <ms> system <ms>". The rusage is the whole process's (RUSAGE_SELF, man7.org getrusage(2),
// https://man7.org/linux/man-pages/man2/getrusage.2.html, listed in docs/reference/SOURCES.md)
// from frame boundary to frame boundary: a game time far above user + system is time the guest
// was blocked, not busy. A frame of 30 ms or more of game time is worth a line; at most kStallCap
// lines a run.
constexpr uint64_t kStallNs = 30000000;
constexpr uint32_t kStallCap = 200;
uint64_t g_stall_t = 0, g_stall_parts = 0, g_stall_dsp = 0, g_stall_fault = 0;
uint64_t g_save_ns = 0, g_stall_save = 0;   // the save steps' time (capture_measure_save)
rusage g_stall_ru{};
uint32_t g_stall_lines = 0;
uint64_t stage_sum() {
  uint64_t parts = 0;
  for (uint64_t v : g_stage) parts += v;
  return parts;
}
void stall_check(uint32_t frame, uint64_t t) {
  rusage ru;
  getrusage(RUSAGE_SELF, &ru);
  if (g_stall_t != 0 && g_stall_lines < kStallCap) {
    const uint64_t wall = t - g_stall_t, other = stage_sum() - g_stall_parts;
    const uint64_t game = wall > other ? wall - other : 0;
    if (game >= kStallNs) {
      ++g_stall_lines;
      const auto ms = [](const timeval& a, const timeval& b) {
        return double(a.tv_sec - b.tv_sec) * 1e3 + double(a.tv_usec - b.tv_usec) / 1e3;
      };
      const rusage& r0 = g_stall_ru;
      fprintf(stderr,
              "guest: STALL frame %u game %.3f ms of %.3f | in it: save %.3f dsp %.3f write-fault "
              "handler %.3f ms | process: %ld voluntary switches, %ld involuntary, %ld major "
              "faults, %ld minor, user %.3f system %.3f ms\n",
              frame - 1, double(game) / 1e6, double(wall) / 1e6,
              double(g_save_ns - g_stall_save) / 1e6, double(g_dsp_ns - g_stall_dsp) / 1e6,
              double(g_fault_ns - g_stall_fault) / 1e6, long(ru.ru_nvcsw - r0.ru_nvcsw),
              long(ru.ru_nivcsw - r0.ru_nivcsw), long(ru.ru_majflt - r0.ru_majflt),
              long(ru.ru_minflt - r0.ru_minflt), ms(ru.ru_utime, r0.ru_utime),
              ms(ru.ru_stime, r0.ru_stime));
    }
  }
  g_stall_t = t, g_stall_ru = ru, g_stall_save = g_save_ns, g_stall_fault = g_fault_ns;
}

// The sums as they are at time t.
Parts parts_now(uint64_t t) {
  Parts p = g_read;
  p.wall = t;
  for (int i = 0; i < kStages; ++i) p.stage[i] = g_stage[i];
  p.dsp = g_dsp_ns, p.fault = g_fault_ns;
  return p;
}
// The frame that ends at time t, kept if it is the window's longest.
void longest_check(uint32_t frame, uint64_t t) {
  const Parts now = parts_now(t), &from = g_at_frame;
  if (g_measure_at == 0 || now.wall - from.wall <= g_longest.wall) return;
  Parts& l = g_longest;
  l.wall = now.wall - from.wall;
  for (int i = 0; i < kStages; ++i) l.stage[i] = now.stage[i] - from.stage[i];
  l.dsp = now.dsp - from.dsp, l.fault = now.fault - from.fault;
  l.read = now.read - from.read, l.will = now.will - from.will;
  l.reads = now.reads - from.reads, l.read_bytes = now.read_bytes - from.read_bytes;
  g_longest_frame = frame - 1;
}
void print_reads(uint32_t frame) {
  fprintf(stderr,
          "guest: MEASURE reads frames %u-%u, over the block: %llu FSFile reads, %llu bytes, "
          "read %.3f ms, write tracking before them %.3f ms\n",
          g_measure_from, frame - 1, (unsigned long long)(g_read.reads - g_read_from.reads),
          (unsigned long long)(g_read.read_bytes - g_read_from.read_bytes),
          double(g_read.read - g_read_from.read) / 1e6,
          double(g_read.will - g_read_from.will) / 1e6);
  const Parts& l = g_longest;
  uint64_t parts = 0;
  for (uint64_t v : l.stage) parts += v;
  fprintf(stderr,
          "guest: MEASURE longest frame %u of frames %u-%u, ms: frame %.3f | game %.3f | compare "
          "%.3f copy %.3f file %.3f | wait %.3f slot %.3f | in the game: %llu FSFile reads, %llu "
          "bytes, read %.3f, write tracking before them %.3f, write-fault handler %.3f, dsp %.3f\n",
          g_longest_frame, g_measure_from, frame - 1, double(l.wall) / 1e6,
          double(l.wall - parts) / 1e6, double(l.stage[kCompare]) / 1e6,
          double(l.stage[kCopy]) / 1e6, double(l.stage[kFile]) / 1e6,
          double(l.stage[kWait]) / 1e6, double(l.stage[kSlot]) / 1e6,
          (unsigned long long)l.reads, (unsigned long long)l.read_bytes, double(l.read) / 1e6,
          double(l.will) / 1e6, double(l.fault) / 1e6, double(l.dsp) / 1e6);
}

// --measure: the parts of the block's compares. "reading" is an estimate: the sampled passes' time
// a page times the pages compared; "rest" is what is left (range checks, bit sets, the walk over a
// page that changed, the prediction).
void print_compare(uint32_t frame, uint32_t n) {
  const CompareShape& a = g_cmp;
  const CompareShape& b = g_cmp_from;
  const double f = 1e6 * n;
  const uint64_t sampled = a.sampled_pages - b.sampled_pages;
  const double page_ns = sampled != 0 ? double(a.sampled_ns - b.sampled_ns) / double(sampled) : 0.0;
  const double total = double(a.total_ns - b.total_ns) / f;
  const double read = page_ns * double(g_pages) / f;
  const double reguard = double(g_shape.guard_ns - g_shape_from.guard_ns) / f;
  const double open = double(a.open_ns - b.open_ns) / f;
  fprintf(stderr,
          "guest: MEASURE compare frames %u-%u, per frame: %.1f passes, %.3f ms: reading %.3f "
          "(%.2f us a page), re-guard %.3f, open predicted %.3f, rest %.3f | re-guard: %.1f calls, "
          "%.1f pages, %.1f open runs of %.1f pages | open predicted: %.1f calls, %.1f pages | %u "
          "guest ranges\n",
          g_measure_from, frame - 1, double(a.passes - b.passes) / n, total, read, page_ns / 1e3,
          reguard, open, total - read - reguard - open, double(g_shape.guards - g_shape_from.guards) / n,
          double(g_shape.guard_pages - g_shape_from.guard_pages) / n,
          double(a.open_runs - b.open_runs) / n, double(a.open_pages - b.open_pages) / n,
          double(a.predict_calls - b.predict_calls) / n,
          double(a.predict_pages - b.predict_pages) / n, unsigned(guest_range_count()));
}

// --measure: at a frame boundary, the line for the window that ends here, every N frames.
void measure_reset(uint64_t at, uint32_t frame) {
  g_measure_at = at, g_measure_from = frame;
  for (uint64_t& v : g_stage) v = 0;
  g_pages = g_flush_pages = g_commands = g_bytes = 0;
  g_faults = g_fault_count;
  g_dsp_ns = 0, g_fault_ns_from = g_fault_ns;
  g_shape_from = g_shape;
  g_cmp_from = g_cmp;
  g_read_from = g_read;
  g_longest = Parts{};
}
void measure_window(uint32_t frame, uint64_t t);
void measure_frame(uint32_t frame) {
  if (g_measure == 0) return;
  memcpy(g_seen_prev, g_seen_now, sizeof g_seen_now);   // the frame that ends here is the previous one
  memset(g_seen_now, 0, sizeof g_seen_now);
  const uint64_t t = now_ns();
  stall_check(frame, t);
  longest_check(frame, t);
  measure_window(frame, t);
  g_stall_parts = stage_sum(), g_stall_dsp = g_dsp_ns;   // after the window's reset, if any
  g_at_frame = parts_now(t);
}
void measure_window(uint32_t frame, uint64_t t) {
  if (g_measure_at == 0) return measure_reset(t, frame);   // the first window starts here
  const uint32_t n = frame - g_measure_from;
  if (n < g_measure) return;
  const double f = 1e6 * n;
  const uint64_t all = t - g_measure_at;
  uint64_t parts = 0;
  for (uint64_t v : g_stage) parts += v;
  fprintf(stderr,
          "guest: MEASURE frames %u-%u, mean ms per frame: frame %.3f | game %.3f | compare %.3f "
          "copy %.3f file %.3f | wait %.3f slot %.3f | per frame: %.1f GX commands, %.0f heap "
          "pages compared, %.0f flush pages compared, %.1f write faults, %.0f record bytes | in the game: dsp %.3f ms per "
          "frame, the write-fault handler over the block: %u faults, %.0f us\n",
          g_measure_from, frame - 1, double(all) / f, double(all - parts) / f,
          double(g_stage[kCompare]) / f, double(g_stage[kCopy]) / f, double(g_stage[kFile]) / f,
          double(g_stage[kWait]) / f, double(g_stage[kSlot]) / f, double(g_commands) / n,
          double(g_pages) / n, double(g_flush_pages) / n, double(g_fault_count - g_faults) / n, double(g_bytes) / n,
          double(g_dsp_ns) / f, unsigned(g_fault_count - g_faults),
          double(g_fault_ns - g_fault_ns_from) / 1e3);
  const FaultShape& s1 = g_shape;
  const FaultShape& s0 = g_shape_from;
  const double distinct = double(s1.distinct - s0.distinct);
  const double guards = double(s1.guards - s0.guards);
  fprintf(stderr,
          "guest: MEASURE faults frames %u-%u, per frame: %.1f faults, %.1f distinct pages, %.1f "
          "re-faults, %.1f adjacent to an earlier page | hot pages %.1f of those %.1f (%.1f%%) | "
          "re-guard per frame: %.1f mprotect calls, %.1f pages, %.1f multi-page, %.1f bridgeable, "
          "%.3f ms (%.1f us a call)\n",
          g_measure_from, frame - 1, double(g_fault_count - g_faults) / n, distinct / n,
          double(s1.refault - s0.refault) / n, double(s1.adjacent - s0.adjacent) / n,
          double(s1.hot - s0.hot) / n, distinct / n,
          distinct > 0 ? 100.0 * double(s1.hot - s0.hot) / distinct : 0.0, guards / n,
          double(s1.guard_pages - s0.guard_pages) / n, double(s1.guard_multi - s0.guard_multi) / n,
          double(s1.guard_bridge - s0.guard_bridge) / n, double(s1.guard_ns - s0.guard_ns) / f,
          guards > 0 ? double(s1.guard_ns - s0.guard_ns) / 1e3 / guards : 0.0);
  print_compare(frame, n);
  print_reads(frame);
  measure_reset(t, frame);
}

// Any exit (ExitProcess, STOP, END) ends the frame being recorded; with --boundary it is
// published and the guest's end written to the control page.
void at_exit() {
  if (!g_on) return;
  g_exiting = true;
  if (!g_frame_ended) frame_end();
  if (g_data != nullptr && (fclose(g_data) != 0 || fclose(g_index) != 0))
    fail("cannot write the recording");
  g_data = nullptr;
  if (g_boundary.control != nullptr) boundary::set_state(g_boundary, boundary::kStopped, g_exit_code);
  g_on = false;
}

// Frame records are built from the first --capture or --boundary on, once.
void start() {
  if (g_on) return;
  g_on = true;
  g_track = (lever_mask() & kLeverTrack) != 0;
  if (g_track) capture_shape::start(kLinear, kPages);
  tracking_start();
  if (const char* predict = getenv("GUEST_TEST_CAPTURE_PREDICT")) {
    if (strcmp(predict, "off") != 0) fail("GUEST_TEST_CAPTURE_PREDICT: only off");
    g_no_predict = true;
  }
  frame_begin();
  atexit(at_exit);
}

FILE* create(const char* dir, const char* name, const char magic[8], uint32_t third) {
  char path[4096];
  if (snprintf(path, sizeof path, "%s/%s", dir, name) >= int(sizeof path)) return nullptr;
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
  FILE* file = fd < 0 ? nullptr : fdopen(fd, "wb");
  if (file == nullptr) return nullptr;
  const uint32_t words[2] = {kVersion, third};
  if (fwrite(magic, 1, 8, file) != 8 || fwrite(words, 4, 2, file) != 2) return nullptr;
  return file;
}

// A shadow of `size` bytes, its bytes not set; nullptr when there is no memory.
uint8_t* shadow_new(uint32_t size) {
  void* at = nullptr;
  return posix_memalign(&at, kShadowAlign, size) == 0 ? static_cast<uint8_t*>(at) : nullptr;
}

// The shadow covers the linear heap up to `end`, in whole pages (new bytes zero, as the heap's
// are).
void shadow_grow(uint32_t end) {
  const uint32_t want = (end - kLinear + kPage - 1) & ~(kPage - 1);
  if (want <= g_shadow_size) return;
  uint8_t* grown = shadow_new(want);
  if (grown == nullptr) fail("out of memory");
  if (g_shadow_size != 0) memcpy(grown, g_shadow, g_shadow_size);
  free(g_shadow);
  memset(grown + g_shadow_size, 0, want - g_shadow_size);
  g_shadow = grown;
  g_shadow_size = want;
}

// --measure: the open runs of [from, to) and their pages, a word of the bit set at a time.
void count_open(uint32_t from, uint32_t to) {
  uint32_t carry = 0;   // the page before this word's first one is open
  for (uint32_t k = from; k < to; k = (k | 31) + 1) {
    const uint32_t stop = to < (k | 31) + 1 ? to : (k | 31) + 1;
    const uint32_t bits = (stop - k == 32 ? ~0u : (1u << (stop - k)) - 1) << (k & 31);
    const uint32_t open = ~g_guarded[k >> 5] & bits;
    g_cmp.open_pages += uint32_t(__builtin_popcount(open));
    g_cmp.open_runs += uint32_t(__builtin_popcount(open & ~(open << 1 | carry)));
    carry = open >> 31;
  }
}

// Write-protects pages [from, to) (indices) that a compare left equal to the shadow.
void guard(uint32_t from, uint32_t to) {
  if (from == to) return;
  if (g_measure != 0) count_open(from, to);
  const uint64_t t0 = g_measure != 0 || g_track ? now_ns() : 0;
  if (mprotect(reinterpret_cast<void*>(kLinear + from * kPage), (to - from) * kPage, PROT_READ) != 0)
    fail("cannot write-protect the linear heap");
  if (g_track) capture_shape::protect(from, to - from, true, now_ns() - t0);
  if (g_measure != 0) {
    g_shape.guard_ns += now_ns() - t0;
    ++g_shape.guards;
    g_shape.guard_pages += to - from;
    if (to - from > 1) ++g_shape.guard_multi;
    bool bridge = g_guard_last_to != 0 && from > g_guard_last_to && from - g_guard_last_to <= kBridge;
    for (uint32_t k = g_guard_last_to; bridge && k < from; ++k) bridge = bit(g_guarded, k);
    if (bridge) ++g_shape.guard_bridge;
    g_guard_last_to = to;
  }
  for (uint32_t i = from; i < to; ++i) bit_set(g_guarded, i);
}

// Whether pages [from, to) lie in writable guest memory: one range, or ranges that follow each
// other (each ControlMemory commit is one).
bool writable_pages(uint32_t from, uint32_t to) {
  uint32_t at = kLinear + from * kPage;
  const uint32_t end = kLinear + to * kPage;
  while (at < end) {
    uint32_t next = at;
    for (uint32_t k = 0; k < guest_range_count() && next == at; ++k) {
      uint32_t base = 0, len = 0;
      bool writable = false;
      guest_range_get(k, &base, &len, &writable);
      if (writable && at >= base && at - base < len) next = base + len;
    }
    if (next == at) return false;
    at = next;
  }
  return true;
}

// (b): whether the open guard run [from, to) may grow to page `at` over the pages between: each
// guarded, not dirty and writable guest memory (a freed page's guard bit may be stale), so the call
// that makes them read-only again changes none of them.
bool bridgeable(uint32_t from, uint32_t to, uint32_t at) {
  if (from == to) return false;
  for (uint32_t k = to; k < at; k = (k | 31) + 1) {   // a word of the bit sets at a time
    const uint32_t stop = at < (k | 31) + 1 ? at : (k | 31) + 1;
    const uint32_t bits = (stop - k == 32 ? ~0u : (1u << (stop - k)) - 1) << (k & 31);
    if ((g_guarded[k >> 5] & ~g_dirty[k >> 5] & bits) != bits) return false;
  }
  return writable_pages(to, at);
}

// (c): opens the listed pages that are guarded and writable guest memory (a freed page's guard
// bit may be stale), runs of them in one call each.
void open_predicted(const capture_predict::List& list) {
  const auto closed = [](uint32_t i) {
    return bit(g_guarded, i) && !bit(g_dirty, i) && guest_range_writable(kLinear + i * kPage, kPage);
  };
  uint32_t from = 0, to = 0;   // the run being joined, [from, to), empty at first
  const auto open = [](uint32_t at, uint32_t n) {
    if (unguard_run(at, n) && g_measure != 0) ++g_cmp.predict_calls, g_cmp.predict_pages += n;
  };
  for (uint32_t k = 0; k <= list.n; ++k) {
    const bool take = k < list.n && closed(list.page[k]);
    if (k < list.n && !take) continue;
    if (take && from != to && list.page[k] - to <= kJoin) {
      uint32_t i = to;
      while (i < list.page[k] && closed(i)) ++i;
      if (i == list.page[k]) {
        to = list.page[k] + 1u;
        continue;
      }
    }
    if (from != to) open(from, to - from);   // refused: it faults as any page
    if (take) from = list.page[k], to = from + 1;
  }
}

// One MEMORY record of the guest's bytes at [addr, addr + size); the part inside the linear heap
// is copied into the shadow too: what a replay holds there from now on.
void memory_record(uint32_t addr, uint32_t size) {
  static const uint8_t zeros[3] = {};
  const uint32_t pad = (4 - size % 4) % 4;
  if (size > 0xFFFFFFF0u - pad) fail("a memory range is larger than 4 GiB");
  record(kRecordMemory, 8 + size + pad);
  put_u32(addr);
  put_u32(size);
  put(reinterpret_cast<const void*>(addr), size);
  put(zeros, pad);
  if (addr >= kLinear && addr < kLinearEnd) {   // what a replay now holds there
    const uint32_t n = size < kLinearEnd - addr ? size : kLinearEnd - addr;
    shadow_grow(addr + n);
    memcpy(g_shadow + (addr - kLinear), reinterpret_cast<const void*>(addr), n);
  }
}

// The bytes of a page that differ from the shadow's (capture_shape.h; before the records copy it).
uint32_t bytes_changed(const uint8_t* now, const uint8_t* had) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < kPage; ++i) n += now[i] != had[i] ? 1u : 0u;
  return n;
}

// One MEMORY record per run of 32-byte blocks of the linear heap whose bytes differ from what the
// recording holds, in address order; afterwards a replay's heap equals the guest's. Only the
// dirty pages are compared (write tracking, above); every other page equals the shadow, so the
// records are those a compare of every page writes (a run that reaches a page not compared ends
// at its start, as it ends at a page found equal). A page that is not guest memory (freed) is
// skipped: nothing may read it. A compared page that is writable guest memory is guarded again;
// one that is not writable (a read-only commit) stays dirty and is compared at every command.
void record_changes() {
  g_flushed = false;
  const uint64_t t0 = stage_start();
  const uint64_t copied = g_stage[kCopy];
  const uint32_t end = linear_heap_end();
  shadow_grow(end);
  for (; g_seen_end < end; g_seen_end += kPage) bit_set(g_dirty, (g_seen_end - kLinear) / kPage);
  uint32_t run = 0;   // the start of the open run, 0 while none is open
  const auto close = [&run](uint32_t at) {
    if (run != 0) memory_record(run, at - run);
    run = 0;
  };
  const uint32_t pages = (end - kLinear) / kPage;
  uint32_t next = 0;                  // the page after the last one compared
  uint32_t guard_from = 0, guard_to = 0;   // the pages to guard, a run of indices
  // The pages this compare found written, for the prediction (ascending, as the loop goes).
  uint16_t written[capture_predict::kPagesPerSlot];
  uint32_t written_n = 0;
  g_guard_last_to = 0;
  if (g_track) capture_shape::pass();
  const bool sample = g_measure != 0 && g_cmp.passes % kSampled == 0;
  for (uint32_t w = 0; w < (pages + 31) / 32; ++w) {
    for (uint32_t bits = g_dirty[w]; bits != 0; bits &= bits - 1) {
      const uint32_t i = w * 32 + uint32_t(__builtin_ctz(bits));
      const uint32_t page = kLinear + i * kPage;
      if (i != next) close(kLinear + next * kPage);   // the pages between equal the shadow
      next = i + 1;
      ++g_pages;
      if (!guest_range_ok(page, kPage)) {   // freed: never guest memory again
        close(page);
        bit_clear(g_dirty, i);
        continue;
      }
      const uint8_t* now = reinterpret_cast<const uint8_t*>(page);
      const uint8_t* had = g_shadow + (page - kLinear);
      uint32_t mask[capture_blocks::kWords];
      const uint64_t t_page = sample ? now_ns() : 0;
      const bool differs = capture_blocks::changed(now, had, mask);
      if (sample) g_cmp.sampled_ns += now_ns() - t_page, ++g_cmp.sampled_pages;
      if (g_track) capture_shape::compared(i, differs ? bytes_changed(now, had) : 0);
      if (!differs) {
        close(page);
      } else {
        for (uint32_t b = 0; b < kPage / kBlock; ++b) {
          if (!bit(mask, b))
            close(page + b * kBlock);
          else if (run == 0)
            run = page + b * kBlock;
        }
      }
      if (!guest_range_writable(page, kPage)) continue;
      const bool wrote = differs || bit(g_faulted, i);
      g_history[i] = uint8_t(g_history[i] << 1 | (wrote ? 1 : 0));
      bit_clear(g_faulted, i);
      if (!g_no_predict && uint32_t(__builtin_popcount(g_history[i])) >= kOften) continue;   // (d): stays open
      if (wrote && written_n < capture_predict::kPagesPerSlot) written[written_n++] = uint16_t(i);
      bit_clear(g_dirty, i);
      if (i != guard_to && !bridgeable(guard_from, guard_to, i))
        guard(guard_from, guard_to), guard_from = i;
      guard_to = i + 1;
    }
  }
  close(kLinear + next * kPage);
  // After the compare and its records (which read the pages): nothing has written since.
  guard(guard_from, guard_to);
  if (const capture_predict::List* list = g_predict.next(written, written_n); list != nullptr && !g_no_predict) {
    const uint64_t t_open = stage_start();
    open_predicted(*list);
    if (g_measure != 0) g_cmp.open_ns += now_ns() - t_open;
  }
  if (g_measure != 0) {
    const uint64_t spent = now_ns() - t0 - (g_stage[kCopy] - copied);
    g_stage[kCompare] += spent;
    g_cmp.total_ns += spent;
    ++g_cmp.passes;
  }
}

}  // namespace

bool capture_set(const char* dir, const char** why) {
  *why = "the directory name is empty";
  if (dir[0] == 0) return false;
  *why = "cannot make the directory";
  if (mkdir(dir, 0755) != 0 && errno != EEXIST) return false;
  *why = "cannot create capture.bin and index.bin in the directory";
  g_data = create(dir, "capture.bin", "PICACAP", 16);   // version, offset of the first frame
  g_index = create(dir, "index.bin", "PICAIDX", 16);    // version, bytes per entry
  if (g_data == nullptr || g_index == nullptr) return false;
  g_offset = 16;
  start();
  return true;
}

bool capture_boundary_set(const char* path, const char** why) {
  // The first frame published is the one being recorded: 0, or a loaded state's.
  if (!boundary::attach(path, &g_boundary, why, g_frame)) {
    g_boundary.control = nullptr;
    return false;
  }
  boundary::set_state(g_boundary, boundary::kRunning, 0);
  start();
  return true;
}

// --- savestates over the boundary (boundary.h, "Savestates") ---------------------------------
bool capture_boundary_on() { return g_boundary.control != nullptr; }

uint32_t g_state_taken = 0;    // the request word taken last (app_state starts 0)
uint32_t g_state_word = 0;     // the one being answered

uint32_t capture_boundary_state_request(char* dir) {
  if (g_boundary.control == nullptr) return 0;
  const uint32_t word = boundary::load_state_request(*g_boundary.control, dir);
  if (word == g_state_taken) return 0;
  g_state_taken = g_state_word = word;
  return word & 0xFF;
}

void capture_boundary_state_answer(uint32_t result) {
  if (g_boundary.control != nullptr) boundary::answer_state(g_boundary, g_state_word, result);
}

bool capture_boundary_ask_renderer(uint32_t frame, const char* dir) {
  if (g_boundary.control == nullptr) return false;
  char line[160];
  switch (boundary::ask_renderer(g_boundary, frame, dir)) {
    case boundary::Ask::kWritten:
      return true;
    case boundary::Ask::kNotWritten:
      return false;
    case boundary::Ask::kStop:
      // At the save point frame `frame` was begun and holds nothing: at_exit ends it.
      snprintf(line, sizeof line, "guest: END the app asked to stop after %u frames", g_frame);
      boundary_end(5, line, false);
      return false;
    case boundary::Ask::kGone:
      snprintf(line, sizeof line, "guest: END the app is gone after %u frames", g_frame);
      boundary_end(6, line, false);
      return false;
  }
  return false;
}

void capture_boundary_load_end(const char* dir) {
  char line[600];
  snprintf(line, sizeof line, "guest: END the app asked for a load of %s after %u frames", dir, g_frame);
  boundary_end(7, line, false);
  exit(7);   // not reached: boundary_end exits outside at_exit
}

// --boundary's input block (runtime/shared/boundary.h, "Input"): the app's latest sample, read
// without waiting; the latch applied by boundary::take_input, which also acknowledges the
// sample. False without --boundary, setting nothing.
bool capture_boundary_input(uint32_t* pad, uint32_t* latched, uint32_t* touch_xy,
                            uint32_t* touch_down, uint32_t* cpad, uint32_t* gyro, int32_t* grav) {
  if (g_boundary.control == nullptr) return false;
  static boundary::Reader reader;   // its sample is kept when every try met the app in a write
  *pad = boundary::take_input(*g_boundary.control, reader);
  const boundary::Input& last = reader.last;
  *latched = last.pressed, *touch_xy = last.touch_xy, *touch_down = last.touch_down;
  *cpad = last.cpad;
  gyro[0] = last.gyro_yaw, gyro[1] = last.gyro_pitch, gyro[2] = last.gyro_roll;
  grav[0] = last.grav_x, grav[1] = last.grav_y, grav[2] = last.grav_z;
  return true;
}

// --boundary's marks (runtime/shared/boundary.h, "Marks"): the count the app wrote last; 0
// without the boundary.
uint32_t capture_boundary_mark() {
  return g_boundary.control == nullptr ? 0 : boundary::load_mark(*g_boundary.control);
}

// --boundary's system event (runtime/shared/boundary.h, "System events"), as APT's
// notification: the word the app wrote last against the last one taken. Held while `can_take`
// is false, named once in the log; a word the app does not write stops by name.
uint32_t capture_boundary_event(uint32_t frame, bool can_take) {
  if (g_boundary.control == nullptr) return 0;
  static uint32_t taken = 0, held = 0;   // app_event starts 0 (create() empties the file)
  const uint32_t word = boundary::load_event(*g_boundary.control);
  if (word == taken) return 0;
  const uint32_t kind = word & 0xFF;
  if (kind != boundary::kEventHome && kind != boundary::kEventSleep)
    hle_stop("boundary event: app_event 0x%08x is not an event the app writes", unsigned(word));
  const char* name = kind == boundary::kEventHome ? "HOME" : "SLEEP";
  if (!can_take) {
    if (held != word)
      fprintf(stderr, "guest: app %s at frame %u held: APT cannot take a notification yet\n", name,
              unsigned(frame));
    held = word;
    return 0;
  }
  fprintf(stderr, "guest: app %s at frame %u queued with APT\n", name, unsigned(frame));
  taken = word;
  return kind == boundary::kEventHome ? 1 : 3;
}

void capture_exit_code(int code) { g_exit_code = code; }

bool capture_measure_on() { return g_measure != 0; }
void capture_measure_save(uint64_t ns) { g_save_ns += ns; }

// --- savestates (state.cpp) -------------------------------------------------------------------
// What the frame records depend on from before the save point is the frame number and the shadow
// (the recording's delta base): from equal shadows the compares find the same bytes and write the
// same records. The write tracking is not stored: a loaded run starts with every page dirty
// (g_seen_end at the heap's start), and a compare of a page equal to the shadow writes nothing,
// so its records are those of the run that was never stopped. The files, the boundary's mapping
// and the frame record being built are not stored either: at the save point the frame record of
// frame `frame` holds no record yet (capture_frame just began it).
bool capture_state_on() { return g_on; }
uint32_t capture_state_frame() { return g_frame; }
uint32_t capture_shadow_size() { return g_shadow_size; }
const char* capture_state_refusal() {
  return g_on && g_records != 0 ? "--capture or --boundary: the frame record already holds records"
                                : nullptr;
}

// The shadow's page at heap offset `offset` (a multiple of the page, below capture_shadow_size())
// when it is guest memory and its bytes differ from the guest's there; else nullptr. Only those
// pages are stored: a load takes every other page of the shadow from the loaded heap (a page
// that is not guest memory is never compared again, record_changes, so its shadow is not kept).
const uint8_t* capture_shadow_page(uint32_t offset) {
  const uint32_t page = kLinear + offset;
  if (!guest_range_ok(page, ::kPage)) return nullptr;
  const uint8_t* had = g_shadow + offset;
  return memcmp(had, reinterpret_cast<const void*>(page), ::kPage) != 0 ? had : nullptr;
}

// A load, after guest memory is in place and before capture_set/capture_boundary_set: the frame
// being recorded is `frame`, and the shadow `size` bytes (a multiple of the page), each guest page
// of it the heap's bytes, every other page zero; the stored pages follow (capture_shadow_at).
bool capture_state_load(uint32_t frame, uint32_t size) {
  g_frame = frame;
  free(g_shadow);
  g_shadow = nullptr;
  g_shadow_size = 0;
  if (size == 0) return true;
  g_shadow = shadow_new(size);
  if (g_shadow == nullptr) return false;
  memset(g_shadow, 0, size);
  g_shadow_size = size;
  for (uint32_t at = 0; at < size; at += ::kPage)
    if (guest_range_ok(kLinear + at, ::kPage))
      memcpy(g_shadow + at, reinterpret_cast<const void*>(kLinear + at), ::kPage);
  return true;
}
// Where the shadow's byte at heap offset `offset` (below the size capture_state_load gave) is.
uint8_t* capture_shadow_at(uint32_t offset) { return g_shadow + offset; }

void capture_gx(const uint32_t* entry) {
  if (!g_on) return;
  // Every command reads memory but FlushCacheRegions (5), which records its buffers itself.
  ++g_commands;
  if ((entry[0] & 0xFF) != 5) record_changes();
  record(kRecordGx, 32);
  put(entry, 32);
}

void capture_list(uint32_t addr, uint32_t size) {
  if (!g_on) return;
  record(kRecordList, 8 + size);   // ProcessCommandList: size is a multiple of 8
  put_u32(addr);
  put_u32(size);
  put(reinterpret_cast<const void*>(addr), size);
}

void capture_memory(uint32_t addr, uint32_t size) {
  if (!g_on) return;
  memory_record(addr, size);
}

// A flush outside a GX command (FlushDataCache, StoreDataCache). Outside the linear heap its
// range is recorded here. Inside it nothing is compared or recorded (issue #283). A replay reads
// memory at a GX command, before which record_changes() records every block that differs from
// what the recording holds, and to show a screen, after a frame's records: frame_end() runs
// record_changes() before the FBINFO record when a flush came after the frame's last one. So at
// each GX command a replay holds the bytes it held when the flush made a record of its own,
// including a write after the flush, which the command's compare recorded then as well. At a
// frame's end it holds the guest's bytes as they are then: what was written after the flush, or
// without one, is there already (this title does that in every other frame: a 700-frame run on
// the host, both ways recorded, differed at frame ends only, before no GX command, and in no
// picture). FBLOAD (at a VBlank, so in front of those records) only names the framebuffers: the
// replay reads their bytes after the frame's last record. GX FlushCacheRegions and
// capture_memory keep whole records. A savestate is made after frame_end(), so no flush is
// pending in it.
// ASSUMPTION: no screen's framebuffer is written again between its flush and the frame's end; a
// replay would show the newer bytes where a record at the flush showed the flushed ones; flips
// if a picture is seen torn or ahead of the game's.
// ASSUMPTION: the game does not write bytes, flush them and write the recorded bytes back with no
// GX command between over memory the replay holds its own GPU output in (a transfer, a copy, a
// flushed render target): the compare finds nothing and the replay keeps its output, where a
// record at the flush and one at the command put the old bytes over it; flips if a frame's
// picture differs from the one a record at each flush gives.
// ASSUMPTION: nothing reads linear memory that was written, flushed and freed before the next GX
// command and the frame's end: a freed page is not compared, so those bytes are never recorded;
// flips if a draw or a screen is seen to read freed memory.
void capture_flush(uint32_t addr, uint32_t size) {
  if (!g_on) return;
  if (addr < kLinear || addr >= kLinearEnd) return memory_record(addr, size);
  g_flushed = true;
  const uint32_t n = size < kLinearEnd - addr ? size : kLinearEnd - addr;
  if (n < size) memory_record(addr + n, size - n);   // past the heap's end: as outside it
}

void capture_framebuffer_info() {
  if (!g_on) return;
  fbinfo();
}

// FBLOAD: the framebuffer info as GSP loads it at a VBlank pair, before it clears the flags
// (ipc_gsp.cpp, gsp_vblank); the same 0x80 bytes as FBINFO.
void capture_framebuffer_load() {
  if (!g_on) return;
  const uint8_t* info = gsp_framebuffer_info();
  if (info == nullptr) return;   // gsp_vblank loads nothing before the block is mapped
  record(kRecordFbLoad, kFbInfoBytes);
  put(info, kFbInfoBytes);
}

void capture_frame(uint32_t frame) {
  if (!g_on) return;
  frame_end();
  g_frame = frame;
  g_predict.frame(frame);
  frame_begin();
  if (g_track) capture_shape::frame(frame - 1);
  measure_frame(frame);
}

// A system call is about to write [addr, addr+size) of guest memory: the kernel's write does not
// fault (pread via read returns EFAULT instead of raising SIGSEGV), so the guarded pages there
// become writable and dirty now.
void capture_will_write(uint32_t addr, uint32_t size) {
  if (!g_on || size == 0) return;
  const uint64_t from = addr > kLinear ? addr : kLinear;
  const uint64_t to = uint64_t(addr) + size < kLinearEnd ? uint64_t(addr) + size : kLinearEnd;
  constexpr uint32_t page = 0x1000;   // the tracking's page size
  for (uint64_t i = (from - kLinear) / page; from < to && kLinear + i * page < to; ++i)
    if (bit(g_guarded, uint32_t(i)) && !unguard(uint32_t(i))) fail("cannot make the linear heap writable");
}

// --measure: an FSFile Read of `bytes`: capture_will_write ran from t0 to t1, the preads from t1
// to now. t0 and t1 are capture_measure_clock()'s, which is 0 while off.
uint64_t capture_measure_clock() { return stage_start(); }
void capture_measure_read(uint32_t bytes, uint64_t t0, uint64_t t1) {
  if (g_measure == 0) return;
  g_read.will += t1 - t0;
  g_read.read += now_ns() - t1;
  ++g_read.reads;
  g_read.read_bytes += bytes;
}

// --measure: around each audio frame of the DSP, so that the MEASURE line names its time inside
// the game's. Nothing without --measure.
void capture_dsp_begin() {
  if (g_measure == 0) return;
  g_dsp_wait0 = g_stage[kWait];
  g_dsp_t0 = now_ns();
}
void capture_dsp_end() {
  if (g_measure == 0 || g_dsp_t0 == 0) return;
  g_dsp_ns += (now_ns() - g_dsp_t0) - (g_stage[kWait] - g_dsp_wait0);
  g_dsp_t0 = 0;
}

// --boundary's audio ring (runtime/shared/boundary.h, "Audio"): one audio frame of the mixer, at
// the idle that raised it. Returns at once without --boundary or without a consumer; otherwise
// the ring wait is the wait stage, so --measure's dsp time leaves it out. The app asking to stop
// ends the run as at the frame queue (exit 5, the frame not ended); the app gone at a wait's
// timeout ends it with exit 6; a broken ring stops by name (exit 3).
void capture_boundary_audio(const int16_t* frame) {
  if (g_boundary.control == nullptr || g_boundary.control->audio_consumer == 0) return;
  static boundary::AudioWriter writer;
  char line[160];
  const uint64_t t0 = stage_start();
  const boundary::Audio a = boundary::write_audio(g_boundary, writer, frame);
  stage_add(kWait, t0);
  switch (a) {
    case boundary::Audio::kWritten:
    case boundary::Audio::kDropped:
      return;
    case boundary::Audio::kStop:
      snprintf(line, sizeof line, "guest: END the app asked to stop after %u frames", g_frame);
      return boundary_end(5, line, false);
    case boundary::Audio::kGone:
      snprintf(line, sizeof line, "guest: END the app is gone after %u frames", g_frame);
      return boundary_end(6, line, false);
    case boundary::Audio::kBad:
      snprintf(line, sizeof line,
               "guest: STOP boundary: audio_read %u is not within the ring behind audio_written %u",
               boundary::load(g_boundary.control->audio_read),
               boundary::load(g_boundary.control->audio_written));
      return boundary_end(3, line, false);
  }
}

bool capture_measure_set(const char* text, const char** why) {
  *why = "not a number of frames from 1 to 100000";
  if (text[0] < '1' || text[0] > '9') return false;
  char* end = nullptr;
  const unsigned long n = strtoul(text, &end, 10);
  if (*end != 0 || n > 100000) return false;
  g_measure = uint32_t(n);
  return true;
}
