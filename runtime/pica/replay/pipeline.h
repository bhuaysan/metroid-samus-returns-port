// The replay's renderer: what a DRAWELEMENTS (pica::Draw) becomes in GL. The draw's 16-bit
// indices and the vertices they name are fetched from the replay's memory into GL buffers, each
// attribute is bound to the shader input register it feeds (an array, or its fixed value), the
// colour and depth buffers are bound (targets.h), the viewport, culling, depth test and write
// masks are set, the vertex shader is translated and compiled (vshader.h), the combiner is
// translated and linked with it (fshader.h) and with the texture units' sampling (textures.h),
// with the alpha test and the fog after it (fog.h), the blend set, and the triangles are drawn
// into the colour and depth buffers. What the fragment stage has no implementation for yet stops
// by name: gas, and the blends and tests fragment_ops() refuses.
#pragma once

#include <stdint.h>

#include "calls.h"
#include "fshader.h"
#include "pica.h"
#include "targets.h"
#include "textures.h"
#include "vshader.h"

namespace pipeline {

// The renderer's lever bit 0: clear (the default) lists each draw's GL calls and makes them at a
// flush point; set, each draw's GL calls are made at once. Read by every Pipeline::draw; set
// before the first draw.
//
// The deferral: with repeats held (hold_repeats()) a draw does all of its own work - the indices
// and arrays into the streams, the caches, the texture decodes and uploads - and lists its GL
// calls (calls.h) instead of making them; draw_held() makes all listed calls back to back. GL
// then runs the calls in the order and with the state they were asked with, because nothing
// that a listed call reads or that reads its result happens in GL before the list is made. The
// flush points: each Targets call that runs GL work (Targets::before_gl: a read-back, a transfer,
// a load, the screens, another framebuffer object or record attachment), memory written
// (written()), a stream or the instances' uniform buffer given a new store (reserve(), the held
// draw's ring), a draw that queries GL (listed calls first, then its own at once) and the
// caller's own draw_held() at the end of a frame. What runs in GL between without a flush, and
// why it may: a texture decoded into a new texture object (no listed call reads it; a listed
// bind names its own), a vertex or fragment shader compiled and linked (new objects; a pipeline
// replaced by a linked pair is retired, never deleted, until the cache goes: fshader.cpp), a
// draw's indices and arrays mapped and written in the streams (unsynchronized, a range no listed
// draw reads), vao_ bound (the listed calls are vao_'s: no one else binds a vertex array but
// Targets' passes, after a flush).
constexpr uint32_t kLeverDirect = 1;
// Bit 5 set: each draw's vertex and fragment shader as two separable programs in a program
// pipeline object. Bit 5 clear (the default): the two linked into one program, drawn with
// glUseProgram, a pair the cache has no binary of linked on the pair thread (fshader.h
// Program::linked, pairlink.h).
constexpr uint32_t kLeverSeparable = 1u << 5;
// Bit 6 clear (the default): several held draws at once (Pipeline, "Slots"), a repeat joining the
// held draw of its kind across draws of other kinds - only with the deferral and linked programs
// (bits 0 and 5 clear): each held draw's call is a hole in the list (calls.h), made when the list
// runs. Set: one held draw, joined only by the draws directly after it.
constexpr uint32_t kLeverSingle = 1u << 6;
// Bit 7 clear (the default): where a second buffer is proven to go through the contents a first
// one has, it is not drawn (once.h, #262). Set: every draw is made.
constexpr uint32_t kLeverBothEyes = 1u << 7;
// The bits of a caller's lever mask that are the renderer's, not the guest's.
constexpr uint32_t kRendererLevers =
    kLeverDirect | kLeverSeparable | kLeverSingle | kLeverBothEyes;
constexpr uint32_t renderer_levers(uint32_t lever) { return lever & kRendererLevers; }
extern uint32_t levers;

class Pipeline final : public pica::Renderer {
 public:
  // `vram`: pica::kVramBytes bytes from physical pica::kVramPhysical; `fcram`: kFcramBytes from
  // physical kFcramPhysical (the replay's linear heap). Needs a current GLES 3.2 context.
  static constexpr uint32_t kFcramPhysical = targets::kFcramPhysical, kFcramBytes = targets::kFcramBytes;
  // The targets tell the texture cache of their writes to VRAM (textures.h).
  Pipeline(targets::Targets& targets, const uint8_t* vram, const uint8_t* fcram)
      : targets_(targets), vram_(vram), fcram_(fcram) {
    targets_.watch(&textures_);
    targets_.before_gl(&Pipeline::before_gl, this);
    textures_.copies_from(&targets_);
    gl_.set_hole(&Pipeline::hole, this);
  }
  Pipeline(const Pipeline&) = delete;
  Pipeline& operator=(const Pipeline&) = delete;
  ~Pipeline();

  bool flush(const pica::Gpu& gpu, uint32_t* stop) override { return targets_.flush(gpu, stop); }
  bool invalidate(const pica::Gpu& gpu, uint32_t* stop) override {
    return targets_.invalidate(gpu, stop);
  }
  // Everything above (and the unknown-alpha cases, stop_case()), and true when the draw was
  // drawn, or when its alpha test is Never and pica::fragment_ops() passes (it changes no pixel:
  // not drawn, no texture unit read). Else false with the register whose memory is outside VRAM
  // and FCRAM (INDEXBUFFER_CONFIG, ATTRIBBUFFERi_OFFSET), the one Targets::bind or
  // pica::vsh_config() names, the vertex shader's stop (vshader::Cache::get),
  // VSH_ATTRIBUTES_PERMUTATION_LOW (0x2BB) when the program reads an input register no attribute
  // feeds, the one pica::combiner_config() names, for a texture unit a stage reads the one
  // pica::texunit_config() names, SH_OUTMAP_O0 (0x050) when its coordinates are not mapped, its
  // ADDR1 when its levels are not all in VRAM or FCRAM or their data is refused
  // (textures::Cache::bind), the one pica::fragment_ops() names, the combiner translation's stop
  // (fshader::Cache::get), or FRAMEBUFFER_FLUSH (0x111) when GL fails. The GL objects keep what
  // the last draw put there: vao(), the indices at index_offset() of index_buffer(), vertex
  // array b at vertex_offset(b) of vertex_buffer(b); shaders() holds the compiled vertex
  // shaders, programs() the linked programs.
  //
  // The indices and the vertex arrays go one after another into two streams, a buffer for indices
  // and one for vertices of kStreamBytes each, written through glMapBufferRange
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glMapBufferRange.xhtml, listed in
  // docs/reference/SOURCES.md) without waiting for the GPU (GL_MAP_UNSYNCHRONIZED_BIT: no range
  // is written twice before the stream is given new storage, glBufferData with no data,
  // https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glBufferData.xhtml, when a draw's
  // bytes would not fit after the last).
  bool draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t* stop) override;
  // A caller's leave_out hook asks `fn(ctx, gpu, stop)` whether a draw that would stop is left
  // out (pica.h, Renderer::left_out); without one (nullptr, the default) it stops. A draw that
  // draw() refused has changed no pixel of the targets (it fails before its draw call, or after a
  // count that writes nothing); the GL state it set is on this class's record (state_), so the
  // next draw starts from what GL holds.
  using LeftOut = bool (*)(void* ctx, const pica::Gpu& gpu, uint32_t stop);
  void leave_out(LeftOut fn, void* ctx) { left_out_ = fn, left_out_ctx_ = ctx; }
  // fn(ctx) before each draw (replay.h, session_poll).
  void poll(void (*fn)(void*), void* ctx) { poll_ = fn, poll_ctx_ = ctx; }
  bool left_out(const pica::Gpu& gpu, uint32_t stop) override {
    return left_out_ != nullptr && left_out_(left_out_ctx_, gpu, stop);
  }

  uint32_t vao() const { return vao_; }
  uint32_t index_buffer() const { return stream_[1]; }
  uint32_t index_offset() const { return index_at_; }
  uint32_t vertex_buffer(uint32_t) const { return stream_[0]; }
  uint32_t vertex_offset(uint32_t b) const { return vertex_at_[b]; }
  // 16 MiB: a draw's vertex array is at most 65536 vertices of a stride below 256 bytes.
  static constexpr uint32_t kStreamBytes = 16u << 20;
  const vshader::Cache& shaders() const { return shaders_; }
  const fshader::Cache& programs() const { return programs_; }
  const textures::Cache& textures() const { return textures_; }

  // Physical [addr, addr + size) of VRAM or FCRAM was written by something other than the
  // targets (a MEMORY record, a DisplayTransfer): the textures made from it are dropped.
  // A held draw (draw_held()) is drawn first; a GL failure there stops the next draw. Under
  // kLeverDirect the listed calls are made first only when a texture goes: a listed draw has its
  // indices and arrays in the streams already, but may bind that texture.
  void written(uint32_t addr, uint32_t size) {
    issue_held();
    if (textures_.made_from(addr, size)) run_calls();
    textures_.written(addr, size);
  }
  // Physical [addr, addr + size) shares a byte with a colour buffer whose alpha was left unknown
  // (stop_case() below): a reader that copies its bytes as they are (a TextureCopy) would copy
  // that alpha, and stops instead.
  bool alpha_unknown(uint32_t addr, uint32_t size) const { return unknown_alpha(addr, size); }

  // After draw() returned false for one of the unknown-alpha or lighting cases, the case, named
  // after "pica: STOP " (the replay prints it in place of the register's line), else nullptr;
  // cleared by each draw.
  //
  // A draw whose combined alpha depends on the lighting's output with lighting off
  // (pica::Combiner::unknown_alpha) is drawn with its alpha not written, when nothing in the
  // draw shows that alpha: no alpha test but Always, no blend factor of the source alpha on the
  // colour channels. Its colour buffer (address and size) is then kept as one whose alpha no
  // longer is what the guest drew, for the rest of the replay. Every later draw that could read
  // that alpha stops by name: a blend factor of the destination alpha on the colour channels over
  // that buffer, a colour buffer laid over its bytes another way, a depth buffer, an index or
  // vertex array or a texture that shares a byte with it. A DisplayTransfer reads it as before:
  // its only output kind is RGB8. Neither a MEMORY record nor a later draw takes a buffer off the
  // list.
  //
  // For the blend the list is per pixel. Each listed buffer has a record, an R8 texture of its
  // size at colour attachment 1 of every draw into it (Targets::tag): 1 where a draw of the kind
  // above left the alpha, 0 where a draw wrote an alpha of its own (alpha writes on, no blend
  // factor of the destination on the alpha half), unchanged where a draw did not write the alpha
  // or made it from the alpha there. A blend of the destination alpha on the colour channels over
  // a listed buffer first counts, with an occlusion query, the fragments of the same draw (its
  // depth test and alpha test included) that land on a pixel recorded 1; it stops by name when
  // there is one and is drawn when there is none. The other readers still stop on the whole
  // buffer.
  //
  // A draw whose colour channels depend on the lighting's output with lighting off
  // (pica::Combiner::unknown_rgb) first counts, with an occlusion query, its fragments that pass
  // its depth test and alpha test, writing nothing; it stops by name ("... with lighting off
  // reaches a colour") when there is one, and is done, nothing written, when there is none.
  // Under pica::zero_factor only fragments whose other factor of the Modulate is not exactly 0
  // are counted, and with none the draw is drawn as any other (its colour then 0 x value = 0).
  const char* stop_case() const { return stop_case_; }
  // A draw left out (leave_out) leaves no case behind for a later stop of another kind to name.
  void forget_stop_case() { stop_case_ = nullptr; }

  // The colour buffers whose alpha was left unknown: a record of GL alone, which a savestate
  // does not hold, so a save is refused while there is one.
  uint32_t unknown_buffers() const { return unknowns_; }

  // The next draw sends all of its fixed-function state again (state_ below). Call it when GL
  // state was changed by anyone but this class and Targets' passes.
  // Without kLeverSeparable also the program in use (used_).
  void forget_gl_state() { have_ = 0, used_ = 0; }

  // Repeats: a draw of the main path is held - its GL state set, its draw call not yet made - and
  // each following draw that repeats it adds only its c0-c95 as one more instance. A repeat: the
  // register file the same but for the vertex shader's float uniform registers and the draw's
  // triggers (repeat_ignored(), pipeline.cpp), the same draw, shader program and fog table, and
  // nothing run in between. draw_held() makes the held draw's call: one draw as before, or one
  // instanced draw of the held pipeline's variant that reads instance i's c0-c95 from a uniform
  // buffer (vshader::Cache::get, `instanced`). It runs before the next draw that is no repeat,
  // before every Targets call that can run GL work (Targets::before_gl), before memory is
  // written (written()) and when the caller calls draw_held() at the end of a frame, so that GL
  // runs every draw in the guest's order with the state it was set with. False when GL failed
  // (ours: the next draw stops at FRAMEBUFFER_FLUSH, 0x111).
  bool draw_held();
  //
  // Slots (kLeverSingle clear, the default): up to kSlots held draws are open at once, each joined
  // by the repeats of its own draw (repeats() against each). A held draw's call is listed as a
  // hole (calls.h) right after its state, so its instances are drawn there: a repeat that joins
  // it is drawn before the draws listed after the hole. That reorder is allowed only between
  // commuting draws - opaque (blend off, alpha test Always, every colour channel written), depth
  // test Less with depth write on, no colour buffer of unknown alpha - into one colour and depth
  // buffer (another is a flush point): the pixel keeps the nearest fragment whichever comes
  // first. So a repeat joins a slot with draws listed after its hole only when the slot's draw
  // commutes; a draw that does not commute closes every open slot. Each flush point closes all of
  // them (written(), draw_held(), every run of the list).
  // Not exact: two kinds can put fragments of equal depth on one pixel, and under Less the first
  // drawn wins such a tie (tests/pica/g_slots.cpp pins this).
  static constexpr uint32_t kSlots = 4;
  // Repeats are held only after this call, by a caller that calls draw_held() at the end of each
  // frame. Without it every draw is drawn when it comes: a caller that reads the buffers with GL
  // itself (the GL tests, tests/pica/g_*.cpp) sees each draw.
  void hold_repeats() { holds_ = true; }
  // Draws added to a held draw as instances, and the instanced draw calls made, since the start.
  uint64_t instanced_draws() const { return joined_; }
  uint64_t instanced_calls() const { return instanced_calls_; }
  // kLeverDirect: the lists made (flushes with calls listed), the draw calls in them, and the most
  // in one, since the start.
  uint64_t deferred_runs() const { return deferred_runs_; }
  uint64_t deferred_draws() const { return deferred_draws_; }
  uint32_t deferred_most() const { return deferred_most_; }

 private:
  // The fixed-function state a draw sets, as last sent, and which items of it are known (have_,
  // bit per item); a draw sends an item only when it differs or is not known. In a frame only
  // this class and Targets' passes set this state: those put back what they saved, but enable
  // the blend of every draw buffer, so after one (Targets::state_restores) nothing is known.
  // ASSUMPTION: GL keeps such state until it is set again; flips if a draw after another caller's
  // state change shows stale state without forget_gl_state().
  enum : uint32_t {
    kHaveViewport = 1, kHaveCull = 2, kHaveFixed = 4, kHaveDepthFunc = 8, kHaveDepthMask = 16,
    kHaveMask = 32, kHaveBlend = 64, kHaveBlendFunc = 128, kHaveBlendColour = 256, kHaveMask1 = 512,
    kHaveBlendEq = 1024
  };
  struct State {
    int32_t viewport[4];
    uint8_t cull;  // Draw::cull
    bool blend;
    uint32_t depth_func, blend_func[4], blend_eq[2];
    bool depth_mask, mask[4], mask1;
    float blend_colour[4];
  };
  State state_ = {};
  uint32_t have_ = 0, restores_seen_ = 0;
  // Without kLeverSeparable: the linked program this class put in use last (0: not known), so that a
  // draw calls glUseProgram only when its program changes. Targets' passes put back the program
  // they found in use (targets.cpp restore(): GL_CURRENT_PROGRAM), so only forget_gl_state()
  // makes it unknown.
  uint32_t used_ = 0;
  void use(uint32_t program);
  // Puts `p` in use: its linked program without kLeverSeparable, else its pipeline (with no
  // program in use: "If no current program object has been established by glUseProgram, the
  // program objects used for each stage and for uniform updates are taken from the bound program
  // pipeline object, if any",
  // https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glBindProgramPipeline.xhtml, listed
  // in docs/reference/SOURCES.md; targets.cpp's passes leave theirs).
  void bind(const fshader::Program& p);
  void draw_state(const pica::Draw& d);  // all but the blend's (pipeline.cpp)
  void depth_mask(bool on);
  // Repeats (above): the held draw - its register file, draw, program hash, fog table
  // (when its fog is on), the Targets passes seen, its draw call (mode, last index, count, index
  // offset), its pipeline and, from the second instance on, the instanced variant's - and the
  // float uniforms of each instance.
  static constexpr uint32_t kMaxInstances = vshader::kMaxInstances;
  struct Held {
    // Slots: whether the draw commutes (above), gl_.draws() after its hole, and its linked
    // program's values when held (snapshot(): kUniforms flags, then Sent::last's layout).
    bool commuting;
    uint32_t listed;
    uint8_t* snap;
    uint32_t n;  // instances held (0: nothing held)
    uint32_t regs[pica::kNumRegs];
    pica::Draw d;
    uint64_t program_hash;
    bool fog;
    uint32_t fog_table[pica::kFogEntries];
    uint32_t restores;
    uint32_t mode, last, count, index_at, changed;
    uint32_t pipeline, variant;  // Program::id()s: pipelines, or linked programs (without kLeverSeparable)
    // The two programs themselves: without kLeverSeparable either may be a pending pair's separable
    // pipeline (fshader.h set_pair_queue), and a pipeline's name may equal a program's.
    fshader::Program program, variant_program;
    uint32_t bools;   // its b0-b15 (pica_b)
    float c[kMaxInstances][pica::kFloatUniforms][4];
  };
  Held* held_ = nullptr;  // allocated at the first hold
  // Slots: the held draws listed as holes since the last run (pool_[id], hole id = index),
  // and those open (open_, pool indices, oldest first). A draw that does not join parks the open
  // ones (parked_, with closes_ as it was): they are open again only if the draw is held as a
  // commuting one and nothing closed them in between.
  static constexpr uint32_t kPoolMax = 256;  // holes in one list; more run the list first
  Held* pool_[kPoolMax] = {};
  uint32_t npool_ = 0;
  uint32_t open_[kSlots] = {};
  uint32_t nopen_ = 0, parked_ = 0;
  uint64_t closes_ = 0, parked_at_ = 0;
  bool slots_on() const {
    return holds_ && (levers & (kLeverSingle | kLeverDirect | kLeverSeparable)) == 0;
  }
  void close_slots() { nopen_ = parked_ = 0, ++closes_; }
  // A repeat of an open slot's draw joins it (true); else the open slots are parked.
  bool join_slot(const pica::Gpu& gpu, const pica::Draw& d);
  // Opens a slot for draw `d` (its hole listed); nullptr when none can be (the draw is then
  // listed as it is). The caller fills the call's fields.
  Held* open_slot(const pica::Gpu& gpu, const pica::Draw& d, bool commuting);
  // The hole's draw (calls::Log::Hole): its call, or its instanced call with the variant's values.
  static void hole(void* self, uint32_t id);
  void draw_hole(uint32_t id);
  struct Sent;
  void snapshot(Held& h, const Sent& from);
  // Instance i's c0-c95 of `h` written to the uniform ring; false when GL failed. *at its offset.
  bool write_instances(const Held& h, uint32_t* at);
  bool held_failed_ = false;
  uint32_t ubo_ = 0, ubo_end_ = 0, ubo_align_ = 0, ubo_slots_ = 0;
  uint64_t joined_ = 0, instanced_calls_ = 0;
  // The instanced variant of each program made so far (make_variant()): the held draw's program
  // (`of`, both names compared: same_program) and the variant's. Without kLeverSeparable a variant
  // whose pair is pending is not kept.
  struct Variant {
    fshader::Program of, made;
  };
  static bool same_program(const fshader::Program& a, const fshader::Program& b) {
    return a.pipeline == b.pipeline && a.linked == b.linked;
  }
  Variant* variants_ = nullptr;
  uint32_t nvariants_ = 0, cap_variants_ = 0;
  // True when draw `d` repeats the held one (above).
  bool repeats(const pica::Gpu& gpu, const pica::Draw& d) const { return repeats(gpu, d, *held_); }
  bool repeats(const pica::Gpu& gpu, const pica::Draw& d, const Held& h) const;
  // Makes the held draw's instanced variant (held_->variant); false when it cannot be made, and
  // the draws are then drawn one by one.
  bool make_variant(const pica::Gpu& gpu);
  // The variant of `h`'s program, made or from variants_ (*vp); false when it cannot be made.
  bool find_variant(const pica::Gpu& gpu, const Held& h, fshader::Program* vp);
  // Makes draw `d` the held one (its register file, draw, program hash, the passes seen and its
  // c0-c95 as instance 0); false when the uniform buffer cannot hold two instances.
  bool hold(const pica::Gpu& gpu, const pica::Draw& d);
  bool ubo_ready();  // the uniform buffer's limits known (ubo_slots_); false: no room for two
  void fill(Held& h, const pica::Gpu& gpu, const pica::Draw& d);
  bool holds_ = false;
  bool hold_ok_ = true;
  // kLeverDirect (above): the GL calls of the draws, listed while it is on (draw() sets it).
  calls::Log gl_;
  uint64_t deferred_runs_ = 0, deferred_draws_ = 0;
  uint32_t deferred_most_ = 0;
  // The held draw's call, through gl_ (listed or made); false when GL failed (held_failed_).
  bool issue_held();
  // Makes every listed call; an error among them sets held_failed_.
  void run_calls();
  // run_calls(), and the rest of this draw's calls made at once (a query, a texture of its own).
  void direct();  // false: no draw is held any more (no room, or no variant)
  static constexpr uint32_t kUboBytes = 4u << 20;  // the instances' uniform stream
  // Adds a draw call's time to profile::changes (count_changes()'s `changed`).
  static void add_call_time(uint32_t changed, uint64_t ns);
  static void before_gl(void* self);
  void colour_mask(const bool mask[4]);
  static constexpr uint32_t kUnknownBuffers = 4;
  struct UnknownAlpha {
    uint32_t addr, width, height;  // a colour buffer: physical address, FRAMEBUFFER_DIM's sizes
    uint32_t tag, copy;            // its record (R8, 1 = alpha left unknown) and a copy of it
    uint32_t gw, gh;               // the record's size: the buffer's in GL (targets.h, Scale)
  };
  const uint8_t* at(uint32_t addr, uint64_t size) const;
  // True when physical [addr, addr + size) shares a byte with a colour buffer of unknown_.
  bool unknown_alpha(uint64_t addr, uint64_t size) const;
  // Makes u's record and its copy, all 0 (no alpha left unknown yet); false when GL fails.
  static bool make_tag(UnknownAlpha* u);
  // The uniforms a draw sets on its program (pipeline.cpp's table, kUniformInfo), and per linked
  // program their locations, looked up once, and the bytes last sent. A program keeps a uniform's
  // value until it is set again or the program is linked again
  // (https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glUniform.xhtml, listed in
  // docs/reference/SOURCES.md), and the cache's programs are linked once: a value equal to the
  // last one sent need not be sent again.
  enum Uniform : int {
    kUC, kUB, kUDepth, kUConst, kUSampler0, kUSampler1, kUSampler2, kUBias, kUBorder,
    kUBorderAxes, kUFogColour, kUFogLut, kUAlphaRef, kUTagValue, kUTagMap, kUBuffer, kULit,
    kULight, kUSpec, kULutD0, kULutFr, kUAtten, kULutDa, kUniforms
  };
  // Without kLeverSeparable a record is a linked program's, of both stages' uniforms: each pair has
  // its own (its own GL program name), and a variant gets the held program's values (make_variant).
  struct Sent {
    uint32_t program;  // the separate program it records (glProgramUniform)
    int32_t loc[kUniforms];
    bool have[kUniforms];
    uint8_t* last;  // each uniform's bytes at its offset (pipeline.cpp, kUniformAt)
  };
  Sent& sent(uint32_t program);
  // Sends uniform u (its size and type from the table) to the record's program (glProgramUniform,
  // https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glProgramUniform.xhtml, in use or
  // not), unless the program has that value already; nothing when the program has no such
  // uniform.
  void set(Sent& s, Uniform u, const void* value) { set(s, u, value, gl_); }
  void set(Sent& s, Uniform u, const void* value, calls::Log& log);
  Sent** sent_ = nullptr;  // by program name; nullptr until that program's first draw
  uint32_t sent_cap_ = 0;
  uint32_t query_ = 0;  // the occlusion query of the blend's count
  // Sets stop_case_ to "<name of reg> <what>" and *stop to reg; returns false.
  bool refuse(uint32_t reg, const char* what, uint32_t* stop);
  UnknownAlpha unknown_[kUnknownBuffers] = {};
  uint32_t unknowns_ = 0;
  char stop_line_[192] = {};
  const char* stop_case_ = nullptr;
  LeftOut left_out_ = nullptr;
  void (*poll_)(void*) = nullptr;
  void* poll_ctx_ = nullptr;
  void* left_out_ctx_ = nullptr;
  targets::Targets& targets_;
  const uint8_t* vram_;
  const uint8_t* fcram_;
  uint32_t vao_ = 0;
  // The two streams (0 vertices, 1 indices), where the next bytes go in each, and where the last
  // draw's indices and vertex arrays are.
  uint32_t stream_[2] = {}, stream_end_[2] = {}, index_at_ = 0, vertex_at_[12] = {};
  uint32_t enabled_ = 0;  // the attribute arrays enabled in vao_, by register
  // The texture units' GLSL (pica::texunit_glsl) of the last draw that read a unit, and what it
  // was made from - the units read and the vertex shader's outputs, their semantics and the
  // texture coordinates' places, which is all texunit_glsl() reads. A draw with the same is given
  // the same text, not a new one (vsnprintf on every draw).
  struct TextFrom {
    uint32_t units, outputs, semantics;
    uint8_t texcoord[3][2];
    uint8_t zero[2];  // no padding: compared with memcmp
  };
  static_assert(sizeof(TextFrom) == 20);
  TextFrom text_from_ = {};
  bool text_made_ = false;
  char text_[pica::kTexunitGlslMax] = {};
  // Makes room for `bytes` in stream w (bound to `target`), all in its present store or else
  // in a new one; false when they are more than kStreamBytes.
  bool reserve(int w, uint32_t target, uint64_t bytes);
  // `bytes` of stream w (bound to `target`) for writing, its offset in *at, after the bytes
  // given to the last call; nullptr when GL fails or reserve() made no room for them. Zero
  // bytes map nothing (*at is still set).
  uint8_t* stream(int w, uint32_t target, uint32_t bytes, uint32_t* at);
  vshader::Cache shaders_;
  fshader::Cache programs_;
  textures::Cache textures_;
  // What the last drawn draw had, for profile::changes (profile.h): compared with the next one
  // while profile::on. `attr` holds per attribute its register, type, size and whether fixed,
  // then its stride and offset in its array (arrays) or its value (fixed), zero elsewhere.
  struct Seen {
    bool valid;
    pica::Primitive primitive;
    uint32_t restores, loads, fbo, tag, pipeline, units, texture[3], sampler_calls;
    uint32_t uniform_sends, state_sends, attributes, addr[12];
    uint32_t attr[12][7];
  };
  Seen seen_ = {};
  uint32_t state_sends_ = 0;  // GL state calls sent so far
  // Counts draw `d` (drawn next, with `pipeline`, `units` and record attachment `tag`) in
  // profile::changes and makes it the one seen last; the draw call's time is added after it.
  uint32_t count_changes(const pica::Draw& d, uint32_t pipeline, uint32_t units, uint32_t tag);
};

}  // namespace pipeline
