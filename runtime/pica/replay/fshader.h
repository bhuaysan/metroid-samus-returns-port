// The replay's fragment shaders: the GLSL ES that pica::combiner_glsl() translates, compiled and
// linked into a GL program, either alone with a vertex shader of vshader::Cache in a program
// pipeline or linked together with it into one program, kept in a cache keyed by the vertex
// shader and what the fragment source is made from; and the combiner's uniforms of a draw set on
// a linked program.
//
// Pages: https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glProgramParameteri.xhtml,
// https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glBindProgramPipeline.xhtml,
// https://registry.khronos.org/OpenGL-Refpages/es3.1/html/glProgramUniform.xhtml,
// https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glUseProgram.xhtml,
// https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glUniform.xhtml and
// https://registry.khronos.org/OpenGL-Refpages/es3.0/html/glProgramBinary.xhtml, all listed in
// docs/reference/SOURCES.md.
//
// What a draw binds: the vertex and the fragment shader are linked as two separate programs ("A
// program's GL_PROGRAM_SEPARABLE parameter must be set to GL_TRUE before glLinkProgram is called
// in order for it to be usable with a program pipeline object", glProgramParameteri) and joined
// by a program pipeline: "If no current program object has been established by glUseProgram, the
// program objects used for each stage and for uniform updates are taken from the bound program
// pipeline object, if any" (glBindProgramPipeline). So a fragment shader met the first time is
// linked alone, and each vertex shader is linked alone once. Each stage program takes its own
// uniforms (glProgramUniform).
//
// With `linked` set, the pair is linked into one program instead, drawn with glUseProgram
// ("glUseProgram installs the program object specified by program as part of current rendering
// state", glUseProgram); pipeline, vertex and fragment are then 0. A linked program holds its own
// values of both stages' uniforms ("All active uniform variables defined in a program object are
// initialized to 0 when the program object is linked successfully. They retain the values
// assigned to them by a call to glUniform until the next successful link operation occurs on the
// program object, when they are once again initialized to 0", glUniform), so none is shared with
// another pair.
#pragma once

#include <stdint.h>

#include "combiner.h"
#include "fog.h"
#include "texunit.h"
#include "vshader.h"

namespace fshader {

struct Program {
  uint32_t pipeline, vertex, fragment;
  uint32_t linked;
  // What identifies the program a draw binds, in either mode (a pipeline's or a program's name;
  // one mode per cache's use).
  uint32_t id() const { return linked != 0 ? linked : pipeline; }
};

class Cache {
 public:
  Cache() = default;
  Cache(const Cache&) = delete;
  Cache& operator=(const Cache&) = delete;
  ~Cache();

  // The pipeline of vertex shader `vs` (a shader object of `vs_cache`) and the fragment shader of
  // `c` with the outputs of `v`, in `*program`: from the cache, or made once. `textures` as
  // pica::combiner_glsl() takes it (nullptr when no texture unit is used); a program made with
  // it is keyed by its text. Returns pica::kNumRegs, the pica::combiner_glsl() stop, or 0x111
  // when GL does not compile or link a stage or the pipeline does not validate (a failure of
  // ours, not the game's: the info log goes to stderr). Needs a current GLES 3.1 context.
  // `alpha_func` as pica::combiner_glsl() takes it, part of the key, and so is `count`
  // (pica::kCountNone, or a program that only counts fragments, pica::combiner_glsl()) and
  // `w_buffer` (pica::combiner_glsl()'s W-buffer mode; part of the key only when set, so every
  // Z-buffer key stays as it was).
  // A stage program is made once per cache, the vertex one per vertex shader, the fragment one
  // per fragment source, however many pipelines share it. With a binary directory set
  // (set_binary_dir) a stage program is loaded from its saved binary when there is one, and `vs`
  // is compiled only when its program has to be linked from source.
  //
  // With `linked` the pair is linked into one program instead (Program::linked; no stage program,
  // no pipeline), one per pair (vertex shader object, fragment source), however many keys share
  // it; `linked` is part of the key. With a binary directory it is loaded from its saved binary
  // (key: "linked", the FNV-1a of the vertex GLSL's and the fragment GLSL's hashes, the driver's
  // strings) when there is one.
  // With a pair queue as well (set_pair_queue), a pair without a saved binary is never linked
  // here: it is queued (once) and the key's program is the pair's separable pipeline
  // (Program::linked 0, as without `linked`) until a later get() of that key finds the binary
  // prelink_pair() saved; from then on it is the linked program. A caller tells the two by
  // Program::linked.
  uint32_t get(const pica::Combiner& c, const pica::VshConfig& v, uint32_t vs,
               const char* textures, Program* program, uint8_t alpha_func, uint8_t count,
               vshader::Cache* vs_cache, bool linked = false, bool w_buffer = false);
  // How many pipelines were made.
  uint32_t size() const { return n_; }
  // How many separate programs were made, vertex and fragment.
  uint32_t vertex_programs() const { return nv_; }
  uint32_t fragment_programs() const { return nf_; }
  // The linked programs made (one per pair), and how many of them were linked from source (not
  // loaded from a binary) and their time of compile, link and save in ms.
  uint32_t linked_programs() const { return np_; }
  uint32_t linked_from_source() const { return np_linked_; }
  // Pairs queued off the render thread whose binary a later get() loaded, and those still
  // drawn with their separable pipeline.
  uint32_t linked_late() const { return np_loaded_late_; }
  uint32_t pending() const { return npending_; }
  double link_ms() const { return link_ms_; }

 private:
  struct Entry {
    uint64_t key;
    Program program;
  };
  struct Stage {
    uint64_t key;      // the vertex shader object's name, or the fragment source's FNV-1a
    uint32_t program;  // its separate program
  };
  Entry* entries_ = nullptr;
  uint32_t n_ = 0, cap_ = 0;
  // The texture text of the last get() and its FNV-1a, so that a draw with the same text (most
  // draws) compares it instead of hashing it byte by byte.
  char text_[pica::kTexunitGlslMax] = {};
  uint64_t text_hash_ = 0;
  bool text_held_ = false;
  Stage* vertex_ = nullptr;
  uint32_t nv_ = 0, capv_ = 0;
  Stage* fragment_ = nullptr;
  uint32_t nf_ = 0, capf_ = 0;
  struct Pair {
    uint32_t vs;       // the vertex shader object
    uint64_t fhash;    // the fragment source's FNV-1a
    uint32_t program;  // the two linked into one program
  };
  Pair* pairs_ = nullptr;
  uint32_t np_ = 0, capp_ = 0, np_linked_ = 0, np_loaded_late_ = 0;
  double link_ms_ = 0;
  // The entries drawn with a separable pipeline while their pair is queued (set_pair_queue):
  // the entry's index, the pair, its binary's key, and g_pairs_ready when last looked for.
  struct Pending {
    uint32_t entry, vs;
    uint64_t fhash, bkey;
    uint32_t seen;
  };
  Pending* pending_ = nullptr;
  uint32_t npending_ = 0, cappending_ = 0;
  uint32_t* retired_ = nullptr;  // pending entries' pipelines, deleted with the cache
  uint32_t nretired_ = 0, capretired_ = 0;
  // The pair's linked program (made once), or 0 when it does not compile or link, or (with a
  // pair queue) when it was queued: then `*queued` is its binary's key.
  uint32_t linked_pair(uint32_t vs, const char* source, uint64_t fhash, vshader::Cache* vs_cache,
                       uint64_t* queued);
  // The separable pipeline of `vs` and the fragment shader of `source` (the stage programs from
  // this cache, their binaries or a link), as get() returns it.
  uint32_t separable(uint32_t vs, const char* source, bool binary, vshader::Cache* vs_cache,
                     Program* program);
  // Entry `entry`'s pair, when its binary has been saved since it was last looked for: loaded and
  // made the entry's program.
  void refresh(uint32_t entry);
};

// Sets the combiner's uniforms on `program` (linked, current): pica_const[0-5], the six stages'
// constant colours, and pica_buffer, the combiner buffer's colour.
void set_uniforms(uint32_t program, const pica::Combiner& c);

// The program-binary cache, process-wide, off (nullptr) by default and so on the host. With a
// directory, a linked program's binary (glGetProgramBinary) is saved there as <key>.bin, the key
// a 64-bit FNV-1a of the stage's GLSL (one file per separate program, the vertex shader's by its
// GLSL hash, the fragment shader's by its GLSL, each with its stage's name) and the GL_RENDERER
// and GL_VERSION strings, so a new translation or another driver never loads an old binary, nor
// a linked pair's under a stage's key; the next process loads it with glProgramBinary instead of
// compiling and linking. A binary the driver refuses (glProgramBinary leaves GL_LINK_STATUS
// false: "A program binary may fail to load if the implementation determines that there has been
// a change in hardware or software configuration from when the program binary was produced such
// as having been compiled with an incompatible or outdated version of the compiler",
// glProgramBinary), or one that does not come back with the separable flag it was saved with, is
// linked from source and saved again; a file that cannot be read or written is only a miss. The
// directory must exist.
void set_binary_dir(const char* dir);
bool binary_dir_set();

// The stage program of `source` (a vertex shader's GLSL when `vertex`, else a fragment shader's)
// compiled and linked as get() does on a miss (separable, binary retrievable) and saved under the
// key get() looks it up by (the stage's name, the 64-bit FNV-1a of `source`, the driver's
// strings), then deleted: a later get() of a draw with that source loads it instead of linking.
// kCached when that file is there already and loads as a whole program (nothing compiled; a file
// cut short, empty or refused by the driver is linked and saved again), kLinked when it was
// linked and its file is there now, kFailed when it does not compile or link, or its binary
// cannot be saved. Needs the binary directory set and a current GLES 3.1 context. Callers on
// several threads at once, each with its own context, must pass distinct sources (each file is
// written through its own .part).
enum class Prelinked : uint8_t { kCached, kLinked, kFailed };
Prelinked prelink(bool vertex, const char* source);
// The key prelink() saves `source`'s program under: the name of its file in the binary directory
// (<key as 16 hex digits>.bin). Needs a current context (the driver's strings are in the key).
uint64_t prelink_key(bool vertex, const char* source);

// Every stage program get() links from source (no binary to load: a draw met a source that
// prelink() did not link) is told to `log`, process-wide, nullptr by default: the stage's name, the FNV-1a
// of its GLSL, its binary key (the file name in the binary directory) and the time of its
// compile, link and save in ms.
using LinkLog = void (*)(const char* stage, uint64_t glsl_hash, uint64_t key, double ms);
void set_link_log(LinkLog log);
// Each linked pair the draws of a Cache ask for (linked from source, loaded from its binary or
// queued for the pair thread) is told once to `log`, process-wide, nullptr by default: the FNV-1a
// of the vertex shader's GLSL, the instances of its variant (0: the vertex program itself,
// vshader::Cache::instances) and the FNV-1a of the fragment shader's GLSL. The text of the
// variant, and so its hash and the pair's, depends on the GL's uniform block size; the instances
// tell the two kinds of pair apart on any GL.
using PairLog = void (*)(uint64_t vertex_hash, uint32_t instances, uint64_t fragment_hash);
void set_pair_log(PairLog log);
// Each saved binary a Cache's get() reads and gives to glProgramBinary (on the draw's thread) is
// told to `log`, process-wide, nullptr by default: the stage ("vertex", "fragment", "linked", or
// "linked late" for a queued pair's binary a later draw found), its file's key, the time of the
// read and the load in ms, and whether the driver took it. A key with no file is not told.
using LoadLog = void (*)(const char* stage, uint64_t key, double ms, bool ok);
void set_load_log(LoadLog log);

// With `linked` set, a pair that was not linked already is not linked by a draw when a pair queue
// is set (nullptr by default): it is handed to the queue: its binary key, the vertex shader's
// GLSL and the fragment shader's (both only for the call: the queue copies what it keeps). The
// draw path never links a pair then. Called on the render thread, inside Cache::get.
using PairQueue = void (*)(uint64_t key, const char* vertex, const char* fragment);
void set_pair_queue(PairQueue queue);
// The pair of `vertex` and `fragment` (GLSL) compiled, linked into one program as Cache::get
// links a pair (not separable, binary retrievable), saved under `key` (the key the queue was
// given) and deleted; then every Cache sees the change and a get() of an entry still pending
// loads it. kCached when the file is there already and loads as a whole program (one that does
// not is linked and saved again), kLinked when it was linked and saved, kFailed otherwise (the
// entry then keeps its separable pipeline). Needs the binary directory and a current GLES 3
// context, of any share group; one call per key at a time.
Prelinked prelink_pair(uint64_t key, const char* vertex, const char* fragment);
// The key a draw looks the pair of these two GLSL texts up by (Cache::get's "linked" binary):
// what prelink_pair() takes. Needs a current context (the driver's strings are in the key).
uint64_t prelink_pair_key(const char* vertex, const char* fragment);
// preload() loads the linked pair saved under each of `keys` (as Cache::get loads one: not
// separable, the driver's link status; a key with no file, a file cut short or refused is skipped,
// a key given twice is loaded once) and holds it; a later draw's load of that key (Cache::get's
// "linked" or "linked late") takes the held program instead of reading the file, and is told to
// set_load_log's log as "linked, preloaded" or "linked late, preloaded" with 0 ms. Returns how many
// are held; drops those an earlier call held first. preload_drop() deletes the programs no draw
// took and returns their count. Both need the binary directory set (preload holds none without
// it) and run on the thread whose context draws, with it current: a held program belongs to that
// context and is handed only to a draw's load there. With `room` set, it is asked before each
// file is loaded and the preload ends at the first false (the keys after it stay unloaded).
uint32_t preload(const uint64_t* keys, uint32_t n, bool (*room)() = nullptr);
uint32_t preload_drop();
// And the fog's, on a program made with Combiner::fog: pica_fog_colour (Z flip in w),
// pica_fog_lut, the table's 128 entries two to a vec4.
void set_fog_uniforms(uint32_t program, const pica::Fog& f);

}  // namespace fshader
