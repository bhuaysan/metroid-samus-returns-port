// The replay's textures: the texture units' images decoded (pica::texture_decode) into GL
// textures, every mipmap level, kept in a cache keyed by address, format, size and levels, and
// bound with a sampler per unit for a draw.
//
// A cached texture is what memory held when it was decoded. Every writer of the replay's memory
// therefore tells the cache (written()): memory records and DisplayTransfer destinations, and the
// render targets' write-back to VRAM (targets::Watcher). A texture whose bytes a writer touched is
// dropped and decoded again at its next use. A TextureCopy that the targets hold in GL
// (Targets::texture_copy) has not written memory: bind() copies it into the texture in GL instead
// (Targets::copies_in), each copy once.
#pragma once

#include <stdint.h>

#include "calls.h"
#include "targets.h"
#include "texunit.h"

namespace textures {

class Cache final : public targets::Watcher {
 public:
  Cache() = default;
  Cache(const Cache&) = delete;
  Cache& operator=(const Cache&) = delete;
  ~Cache();

  // Binds unit n's texture to GL texture unit n with a sampler of `t`'s filters, wraps, border
  // colour and levels. `src` holds its t.bytes bytes (every level). From the cache, or decoded
  // and uploaded so that GL's t = 0 is the last row in memory. Returns pica::kNumRegs, the unit's
  // ADDR1 when texture_decode() refuses the data (an ETC1 block it leaves undefined), or 0x111
  // when GL fails. Needs a current GLES context.
  // The sampler's parameters and the binds go through `gl` (calls.h); a miss's decode and upload
  // into a new texture object are made at once.
  uint32_t bind(uint32_t n, const pica::TexUnit& t, const uint8_t* src,
                calls::Log& gl = calls::direct());

  // `targets` (not owned, or nullptr): the targets whose copies held in GL bind() takes.
  void copies_from(const targets::Targets* targets) { targets_ = targets; }
  // True when bind() of `t` would copy a held copy into its texture: a GL call made at once, so
  // the caller runs what it listed for GL first (a listed draw may sample the texture as it was).
  bool copy_due(const pica::TexUnit& t) const;
  uint32_t copies() const { return copies_; }  // held copies taken into textures so far

  // Physical [addr, addr + size) was written: the textures made from any of those bytes go.
  void written(uint32_t addr, uint32_t size) override;
  // True when a texture held was made from a byte of physical [addr, addr + size): written()
  // would delete it.
  bool made_from(uint32_t addr, uint32_t size) const;

  uint32_t size() const { return n_; }           // textures held
  uint32_t decodes() const { return decodes_; }  // textures decoded so far
  // The GL texture bind() bound last on unit n (0 none yet), and how many sampler parameters it
  // has sent so far.
  uint32_t bound(uint32_t n) const { return bound_[n]; }
  uint32_t sampler_calls() const { return sampler_calls_; }

 private:
  struct Entry {
    uint32_t addr, bytes, format, width, height, levels, texture;
    uint64_t copied;  // the `made` of the last held copy taken into it (0 none)
  };
  // The entry of `t`, or -1.
  int find(const pica::TexUnit& t) const;
  // Whether a texture may hold a byte of [addr, addr + size): false spares the scan of all
  // entries. Most memory records meet no texture; the two scans were 3 % of the render thread
  // (RG DS, in play).
  bool may_hold(uint32_t addr, uint32_t size) const;
  // `by` (1 or -1) textures more on each of the entry's pages.
  void count_pages(const Entry& e, int by);
  const targets::Targets* targets_ = nullptr;
  uint32_t copies_ = 0;
  Entry* entries_ = nullptr;
  uint32_t n_ = 0, cap_ = 0, decodes_ = 0;
  uint32_t samplers_[3] = {}, bound_[3] = {}, sampler_calls_ = 0;
  // What each sampler was last sent (bind()); `set` false before the first.
  struct Sampler {
    int32_t min, mag, wrap_s, wrap_t;
    float min_lod, max_lod;
    float border[4];
    bool set;
  };
  Sampler sampled_[3] = {};
  // The textures that hold bytes of each 4 KiB page, by the page number's low 16 bits: VRAM and
  // the 128 MiB of FCRAM do not meet there.
  static constexpr uint32_t kPageShift = 12, kPages = 1u << 16;
  // A saturated counter stays positive. The exact scan still decides every hit.
  uint8_t pages_[kPages] = {};
};

// Sets the texture uniforms on `program` (current): pica_sampler<n> to texture unit n for each
// unit in `units`, pica_bias to `bias`.
void set_uniforms(uint32_t program, uint32_t units, const float bias[3]);

}  // namespace textures
