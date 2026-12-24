// Where a replayed frame's time goes: the time of each stage of the replay, summed. Off unless a
// caller turns it on; then each Scope adds the time spent in its stage, exclusive: entering a
// stage pauses the one around it, so the stages add up to the time spent in them. Times are the
// CPU's (CLOCK_MONOTONIC) and GL work runs later on the GPU, so a GL call that waits for the GPU
// (glReadPixels, eglSwapBuffers) also carries the GPU time of the work queued before it. With
// `finish` set, gpu_wait() first waits for that work with glFinish, in its own stage, and
// gpu_done() waits in the stage that queued the work, so that a read-back's, a load's time is its
// own (and the draws' GPU time shows as gpu-wait).
#pragma once

#include <stdint.h>

namespace profile {

enum Stage : int {
  kParse,         // a frame outside every stage below: records, command lists, registers
  kDraw,          // a draw on the CPU: vertex and index uploads, state, the GL calls
  kFlush,         // flushing render targets: marking the buffers owed
  kLoad,          // loading render targets from VRAM: tiled to linear, upload
  kGpuWait,       // with `finish`: glFinish before a read-back, a load or a flush's copy (the
                  // GPU work queued before it: mostly the draws')
  kReadColour,    // glReadPixels of a colour buffer
  kDetileColour,  // linear to tiled, colour
  kDepthPass,     // the depth/stencil pack pass and its glReadPixels
  kDetileDepth,   // linear to tiled, depth and stencil
  kTransfer,      // DisplayTransfer
  kShader,        // a vertex or fragment shader not in its cache: translated, compiled and linked
                  // (the cache's misses only)
  kTexUpload,     // a texture not in its cache: decoded and uploaded
  // Parts of kDraw, which is what is left of it.
  kDrawArrays,    // the index scan and the index and vertex arrays' copies into the streams
  kDrawConfig,    // the shader, combiner, texture unit and fragment registers decoded, the caches
                  // looked up (a miss's build is kShader)
  kDrawGl,        // the attributes, uniforms and state set, and glDrawElements
  kStages
};

extern bool on;      // accumulate (default false)
extern bool finish;  // glFinish in gpu_wait() (default false)
extern uint64_t ns[kStages];
extern uint64_t count[kStages];  // how often each stage was entered (a Scope's start)
// The count path's glGetQueryObjectuiv (a draw over a buffer with unknown alpha): calls and their
// time while `on`. A part of kDrawGl, not a stage of its own, so the stages' sums stay what they
// were; reset() clears them.
extern uint64_t query_ns, query_count;
// What changed between one drawn draw and the draw before it (while `on`): a GLES driver checks
// the state changed since the last draw inside the draw call, so the draw call's time follows
// what changed before it. A draw counts in each item that changed for it (and in no item when
// only its vertex range and indices are new).
enum Change : int {
  kChPass,     // a render-target pass (read-back, transfer) ran since the draw before: all state is sent
  kChTarget,   // another framebuffer object or record attachment, or a buffer loaded from VRAM
  kChProgram,  // another program pipeline
  kChTexture,  // another set of units read, or another texture or sampler parameters on one
  kChFormat,   // another attribute layout: register, type, size, stride, offset in its array,
               // a fixed value
  kChUniform,  // a uniform value sent (glProgramUniform)
  kChState,    // fixed-function state sent (viewport, culling, depth, masks, blend)
  kChanges
};
struct DrawChanges {
  uint64_t draws;              // draws counted (the first of a run counts as all changed)
  uint64_t changed[kChanges];  // draws with that item changed
  uint64_t call_ns[kChanges];  // those draws' draw call (glDrawRangeElements) time
  uint64_t none, none_ns;      // draws with no item changed, and their call time
  // Of `none`: the draw before was of the same primitive, triangles (so the two could be one
  // draw call), and of those, the same vertex arrays (the same addresses).
  uint64_t mergeable, same_arrays;
  uint64_t all_ns;             // every counted draw's call time
  uint64_t masks[1u << kChanges], mask_ns[1u << kChanges];  // draws by the set of items changed,
                                                            // and their call time
  // Uniform values sent, by slot (kUniformSlots of them), while `on`; for the float uniforms c
  // (vertex shader): the vec4s that differed from those last sent to that program, and the span
  // from the first such vec4 to the last, summed over the sends.
  static constexpr int kUniformSlots = 23;
  uint64_t sends[kUniformSlots], c_vec4, c_span;
  // Repeats: draws drawn as further instances of a held draw, and the instanced draw calls that
  // drew them.
  uint64_t joined, instanced;
};
extern DrawChanges changes;
// One line: "<n> draws, changed: pass <a> (<us> us) target ... state ...; none <k> (<us> us),
// mergeable <m>, same arrays <s>; call us <mean>; masks <top 6 as hex:count/us>; sends c <n> (vec4
// <v> span <s>) b <n> ... buffer <n>".
void format_changes(char* buf, unsigned long size);

// Render-target loads from VRAM (targets.cpp, Targets::bind), one for each buffer loaded (a
// colour or a depth buffer), by why the surface being filled was free: counted only while `on`,
// like the stages; reset() clears them.
enum LoadCause : int {
  kLoadFirst,       // the surface never held a buffer: first use
  kLoadEvict,       // all kSurfaces buffers held; the one bound longest ago was evicted
  kLoadOverlap,     // a held buffer shared bytes with the new pair, not the same buffer, and was
                    // dropped
  kLoadWrite,       // a write in sync() dropped the held buffer
  kLoadInvalidate,  // FRAMEBUFFER_INVALIDATE dropped the pair's buffers
  kLoadAside,       // only the rows a new buffer lacks, its shared rows taken from a set-aside
                    // copy at another height in GL
  kLoadCauses
};
struct LoadStat {
  uint64_t count;          // buffers loaded in this cause
  uint64_t colour_bytes;   // bytes loaded from VRAM, colour
  uint64_t depth_bytes;    // bytes loaded from VRAM, depth and stencil
};
extern LoadStat loads[kLoadCauses];
// The cause's name in format_loads().
const char* load_cause_name(LoadCause cause);
// Adds one load of a buffer of `bytes`, depth/stencil when `depth`, else colour, for `cause`,
// while `on`.
void record_load(LoadCause cause, bool depth, uint64_t bytes);
// Writes that cleared a held colour or depth buffer in GL instead of dropping it (targets.cpp,
// Targets::sync: a fill over the whole buffer), counted only while `on`; reset() clears it.
extern uint64_t gl_fills;
// Sizes of VRAM ranges for which a known fill spared a scan or a copy.
extern uint64_t fill_scan_bytes_saved, fill_copy_bytes_saved;
// Buffers whose flushed bytes were set aside in GL at a pair switch instead of read back
// (targets.cpp, Targets::set_aside)
extern uint64_t gl_asides;
// Buffers bound at another height in the place of a held or set-aside one whose shared rows were
// taken in GL, copied or cleared to the value both have (targets.cpp, Targets::bind), counted only
// while `on`; reset() clears it.
extern uint64_t gl_resizes;
// Clears in a render pass of their own, not in the pass of a pair's draws (targets.cpp).
extern uint64_t gl_own_clears;
// Render passes of transfers and their 2x2 downscales made (targets.cpp).
extern uint64_t gl_transfer_passes;
// Tiles of 8x8 pixels converted from memory and uploaded to a source texture of the 2x2
// downscale (targets.cpp, Targets::transfer_downscale2), counted only while `on`; reset() clears
// it.
extern uint64_t gl_source_tiles;
// What a picture waits for, does on the CPU instead of GL or copies in GL, each counted by a key that names it
// and why (targets.cpp, replay.cpp), while `on`; reset() clears them.
enum Tally : int {
  kReadBacks,     // a render target, transfer output or copy read back from GL: "<which> <size>:
                  // <who asked>"
  kCpuTransfers,  // a DisplayTransfer or TextureCopy run on the CPU: "<shape>: <what kept it
                  // from GL>"
  kScreenLoads,   // a screen's texture loaded from memory (Targets::screen_texture)
  kClearedLoads,  // of the loads below, those cleared in GL because memory repeats one word
  kGlCopies,      // a whole image or rows of one copied from one GL texture to another:
                  // "<why> <GL size>"
  kUploadedLoads,  // a buffer loaded from memory and not by a clear: "<which> <size>, <rows>
                  // rows: <cause>" (and what kept a buffer of another scale from GL)
  kTallies
};
// Counts one of `t` under the key `format` gives (printf), while `on`.
void record(Tally t, const char* format, ...) __attribute__((format(printf, 2, 3)));
// How many of `t` were counted.
uint64_t tally(Tally t);
// One line: "<name>: <total>; <n> x <key>; ..." in first-seen order ("<name>: 0" for none; "<n>
// under keys not kept" at the end past kTallyKeys keys).
constexpr int kTallyKeys = 48;
void format_tally(char* buf, unsigned long size, Tally t);

// One line: "loads: first <n> (<c> colour, <d> depth bytes), evict ..., overlap ..., write ...,
// invalidate ..., aside ...; fills in GL <n>, resized in GL <n>, set aside in GL <n>".
void format_loads(char* buf, unsigned long size);

// Render-target overlap drops (targets.cpp, Targets::bind): each held pair that loses a buffer
// for sharing bytes with the new pair, by the relation of that pair to the new pair, beside the
// loads' causes: counted only while `on`, like the stages; reset() clears them. Ordered: the first matching kind is counted.
enum OverlapKind : int {
  kOverlapResized,     // same colour and depth addresses, other width or height
  kOverlapColourSame,  // same colour address, other depth address
  kOverlapDepthSame,   // same depth address, other colour address
  kOverlapCrossed,     // the colour range of one pair meets the depth range of the other
  kOverlapPartial,     // none of these: the ranges meet at other start addresses
  kOverlapKinds
};
extern uint64_t overlaps[kOverlapKinds];
// One held pair and the new pair that dropped it: colour and depth addresses, width and height.
struct OverlapPair {
  uint32_t held_colour, held_depth, held_width, held_height;
  uint32_t new_colour, new_depth, new_width, new_height;
};
// A pair of overlap drops and how many times it was seen.
struct OverlapFrequent {
  OverlapPair pair;
  uint64_t count;
};
constexpr int kOverlapFrequent = 4;
// The kOverlapFrequent most frequent overlap pairs, descending by count, ties in first-seen
// order; overlaps_frequent_n of them (0 to kOverlapFrequent).
extern OverlapFrequent overlaps_frequent[kOverlapFrequent];
extern int overlaps_frequent_n;
// Adds one overlap drop of `pair` by `kind` while `on` and updates the frequent list.
void record_overlap(OverlapKind kind, const OverlapPair& pair);
// One line: "overlaps: resized <n>, colour-same <n>, depth-same <n>, crossed <n>, partial <n>;
// frequent: (held 0x<c> 0x<d> <w>x<h> -> new 0x<c> 0x<d> <w>x<h>) <n>, ..." (at most
// kOverlapFrequent pairs; "frequent: none" when no overlap was seen).
void format_overlaps(char* buf, unsigned long size);

// What a slow texture miss (kTexUpload) spent its time on. While tex_slow_ns is non-zero, a
// texture cache times each miss's decode (with the rows' reversal) and its GL calls apart and
// reads the thread's rusage around it (getrusage(2) RUSAGE_THREAD returns the calling thread's
// resource usage, https://man7.org/linux/man-pages/man2/getrusage.2.html, listed in
// docs/reference/SOURCES.md); a miss whose whole took tex_slow_ns or more is kept in tex_slow[]
// for its caller to print and clear (one thread, the replay's). The kernel's memory counters
// (MemStat) are read after a slow miss, and before it either at each miss (tex_mem_each) or from
// the last tex_mem_mark() (the caller's, e.g. once a second). 0 (the default): nothing is timed,
// read or kept.
struct MemStat {
  bool ok;                     // both files read
  uint64_t some_us, full_us;   // /proc/pressure/memory: the "some" and "full" lines' total=
                               // in us (https://www.kernel.org/doc/html/latest/accounting/psi.html)
  // /proc/vmstat: pgscan_direct, pgsteal_direct, pgscan_kswapd, allocstall_* summed,
  // compact_stall, pgmajfault, pgfault, nr_free_pages (a level, not a count)
  // (https://man7.org/linux/man-pages/man5/proc_vmstat.5.html lists nr_free_pages, pgfault,
  // pgmajfault, compact_stall, zone-suffixed pgscan_*/pgsteal_* counters and allocstall).
  // ASSUMPTION: the target /proc/vmstat has the bare pgscan_direct, pgsteal_direct and
  // pgscan_kswapd totals and allocstall_dma, allocstall_dma32, allocstall_normal,
  // allocstall_movable and allocstall_device; these were seen in /proc/vmstat on the x86-64
  // Linux 7.3.8 host, not on either target device. Flips if a target kernel spells the counters
  // only per zone (no bare totals) or has only bare allocstall or another zone list, so a field
  // reads as 0.
  uint64_t scan_direct, steal_direct, scan_kswapd, allocstall, compact_stall, majfault, fault,
      free_pages;
};
// Reads `m` (m->ok false when either file is missing or unreadable).
void memstat_read(MemStat* m);
struct TexMiss {
  uint32_t addr, format, width, height, levels, bytes;
  uint64_t decode_ns, gl_ns, total_ns;  // total also holds the buffers' malloc and free
  uint64_t storage_ns;                  // of gl: glGenTextures to glTexStorage2D's parameters
  long minflt, majflt, nvcsw, nivcsw;   // the replay thread's, over the miss
  double user_ms, sys_ms;
  bool mem_each;                        // `before` was read just before the miss
  MemStat before, after;
};
extern uint64_t tex_slow_ns;
extern bool tex_mem_each;
constexpr uint32_t kTexSlowMax = 8;
extern TexMiss tex_slow[kTexSlowMax];
extern uint32_t tex_slow_n, tex_slow_lost;  // kept, and those past kTexSlowMax (not kept)
// The `before` of the next slow miss while tex_mem_each is false: read now.
void tex_mem_mark();
const MemStat& tex_mem_marked();
// One line: "TEXMISS addr 0x<a> format <f> <w>x<h> levels <l> bytes <b>: ms total <t> decode <d>
// gl <g> (storage <s>); thread faults minor <n> major <n>, switches voluntary <n> involuntary
// <n>, ms user <u> system <s>; memory <since the miss|since the mark>: psi some <us> full <us>,
// pgscan direct <n> kswapd <n>, pgsteal direct <n>, allocstall <n>, compact_stall <n>, pgfault
// <n>, pgmajfault <n>, free pages <before>-><after>" (the counters as differences; "memory not
// read" when a read failed).
void format_tex_miss(char* buf, unsigned long size, const TexMiss& m);
uint64_t now_ns();
// Clears every stage's sum and count, the changes, the loads and the overlaps.
void reset();
// With `finish`: glFinish(), its time in kGpuWait.
void gpu_wait();
// With `finish`: glFinish(), its time in the stage that runs.
void gpu_done();

class Scope {
 public:
  explicit Scope(Stage s);
  ~Scope();
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  int previous_ = -1;
  bool active_ = false;
};

}  // namespace profile
