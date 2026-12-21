// The program list: every fragment program the game's materials can make the renderer link,
// and the one vertex program, known from the RomFS before any play.
//
// A material's register words go through the renderer's own decoders and translation
// (combiner_config, fragment_config, texunit_glsl, combiner_glsl), so a list entry is exactly
// what pipeline::Pipeline::draw would hand fshader::Cache::get for a draw of that material: the
// Combiner, the VshConfig, the texture text, the alpha function, the count and the depth mode
// (Z-buffer and W-buffer; the mode is draw state, not in the material). Nothing here changes how
// a key or a GLSL text is made; the list is a caller of the same code.
//
// No GL, no exceptions, no RTTI: the app and the host tools share it.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "combiner.h"
#include "pica.h"
#include "vsh.h"

namespace shaderlist {

// The RomFS level-3 image (https://www.3dbrew.org/wiki/RomFS, listed in
// docs/reference/SOURCES.md: its header, the four tables, the file data) at byte `base` of the
// open file `fd`, `size` bytes long; read with pread only.
struct RomFs {
  int fd;
  uint64_t base, size;
};

// One register write of a material: register id, the value written with mask 0xF.
struct Word {
  uint16_t reg;
  uint32_t value;
};
constexpr uint32_t kMaxWords = 44;  // 6 lighting + 6 stages x 5 + 6 fragment words = 42 at most

// One row of the walk, for one variant: `override` false is the material's own fragment state,
// true the renderer's override flag. `material` is the index, or -1 for a row that stands for a
// whole model or archive the decode could not read. `why` is set (and `words` empty) for an
// UNDECODED row.
struct Row {
  const char* archive;  // the file's path in the RomFS, UTF-8
  const char* model;    // "<k>:<name>" in a ZAR, "mesh <e>.<s>" in a room, "-"
  int32_t material;
  bool override;
  const Word* words;
  uint32_t n;
  const char* why;
};
using Visit = void (*)(void* ctx, const Row& row);

// What a walk met: RomFS files, the files it decoded (.zar, .zsi, .cmb), models with at least
// one material, rows (each material counted once, and each model or archive that cannot be read),
// and the UNDECODED ones among them: rows with either variant undecoded, and the variants alone.
struct Counts {
  uint32_t files, archives, models, rows, undecoded_rows, undecoded_variants;
};

// Walks the RomFS (each directory's files, then its subdirectories) and calls `visit` for each
// variant of each row (two per row, the material's own state first). False, with a reason in
// `err`, when the RomFS's own tables cannot be read; an archive or model that cannot be decoded
// is a row with `why`, never dropped.
bool walk(const RomFs& fs, Visit visit, void* ctx, Counts* counts, char* err, size_t err_size);

// The vertex program: a SHBIN's vertex executable, loaded into a pica::Gpu the way the upload
// leaves it, its configuration as vsh_config() decodes it, and the 64-bit FNV-1a of vsh_glsl()'s
// text (vshader::Cache::source_hash).
struct Vertex {
  pica::VshConfig config;
  uint64_t glsl_hash;
  uint32_t inputs;
};
// From the bytes of a SHBIN (https://www.3dbrew.org/wiki/SHBIN, listed in
// docs/reference/SOURCES.md): false with a reason in `err` when it is not one vertex executable
// this decodes, or vsh_config()/vsh_glsl() stop. With `glsl`, the text itself too (malloc'd, the
// caller frees it; nullptr on false).
bool vertex_from_shbin(const uint8_t* d, size_t n, Vertex* out, char* err, size_t err_size,
                       char** glsl = nullptr);

// One fragment program: the inputs fshader::Cache::get takes besides the vertex shader object,
// with the VshConfig the list's Vertex::config. `textures` is nullptr or a text the List owns.
// `glsl_hash` is the 64-bit FNV-1a of combiner_glsl()'s text: the hash fshader.cpp's binary_key
// turns into the file name of the program's binary.
struct Program {
  pica::Combiner c;
  const char* textures;
  uint8_t alpha_func, count;
  bool w_buffer;  // DEPTHMAP_MODE 0 (W-buffer), else Z-buffer
  uint64_t glsl_hash;
};

// Why a material variant makes no program (counted, never dropped silently).
enum Skip : uint8_t {
  kSkipWrite,      // a word's write stops the processor
  kSkipCombiner,   // combiner_config() stops
  kSkipFragment,   // fragment_config() stops
  kSkipNever,      // the alpha test's function is Never: the draw makes no program
  kSkipTexcoords,  // a unit the stages read has no coordinates in the VshConfig, or no text
  kSkipGlsl,       // combiner_glsl() stops
  kSkips
};

class List {
 public:
  List() = default;
  List(const List&) = delete;
  List& operator=(const List&) = delete;
  ~List();

  // Builds the list from the RomFS: the vertex program from `vertex_path` (a RomFS path as walk()
  // names files, beginning with '/'), then every decoded material variant (walk()) through the
  // renderer's decoders, with the fog off and on and the depth mode Z-buffer and W-buffer, and for
  // a variant whose draw the renderer decides by an occlusion count narrowed by zero_factor(), its
  // kCountFactorNonZero program too. Programs are distinct by glsl_hash, in the order first met.
  // False, with a reason in `err`, when
  // `vertex_path` is null or empty, the RomFS or the SHBIN cannot be read, or the SHBIN does not
  // decode; a material that cannot be decoded only counts.
  bool make(const RomFs& fs, const char* vertex_path, char* err, size_t err_size);

  const Vertex& vertex() const { return vertex_; }
  // The vertex program's GLSL (vsh_glsl()'s text, the one vertex().glsl_hash is of), and program
  // i's (combiner_glsl() on its inputs with vertex().config: the text its glsl_hash is of) in
  // `*source`, malloc'd for the caller to free; false when combiner_glsl() stops (it did not when
  // the list was made). Both safe to call from several threads at once.
  const char* vertex_glsl() const { return vertex_glsl_; }
  bool glsl(uint32_t i, char** source) const;
  uint32_t size() const { return n_; }
  const Program& operator[](uint32_t i) const { return programs_[i]; }
  // Of size(): the programs with count kCountFactorNonZero.
  uint32_t count_programs() const { return counts_n_; }
  const Counts& counts() const { return counts_; }
  // Material variants decoded, and per Skip those that made no program.
  uint32_t variants() const { return variants_; }
  uint32_t skipped(Skip s) const { return skips_[s]; }
  // Distinct texture texts.
  uint32_t texts() const { return ntext_; }

  // Internal: one decoded variant (walk()'s visitor).
  void add(const Word* words, uint32_t n);

 private:
  // One variant's words through the decoders (add()'s body); a variant that makes no program
  // counts in `skips`, and the function returns false.
  bool add_variant(const Word* words, uint32_t n, uint32_t* skips);
  bool add_program(const pica::Combiner& c, const char* text, uint8_t alpha_func, uint8_t count,
                   bool w_buffer);
  const char* intern(const char* text);
  // Whether `hash` was listed before; adds it.
  bool seen(uint64_t hash);

  Vertex vertex_ = {};
  char* vertex_glsl_ = nullptr;
  Program* programs_ = nullptr;
  uint32_t n_ = 0, cap_ = 0, counts_n_ = 0;
  char** texts_ = nullptr;
  uint32_t ntext_ = 0, captext_ = 0;
  // The GLSL hashes listed: open addressing, the slot 0 meaning empty (a hash 0 by its flag).
  uint64_t* hashes_ = nullptr;
  uint32_t nhashes_ = 0, caphashes_ = 0;
  bool zero_hash_ = false;
  Counts counts_ = {};
  uint32_t variants_ = 0, skips_[kSkips] = {};
  bool failed_ = false;  // an allocation failed
};

}  // namespace shaderlist
