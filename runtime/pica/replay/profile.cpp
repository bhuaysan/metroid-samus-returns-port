// The replay's stage times (profile.h). One thread: the replay runs on the thread that owns the
// GL context.
#include "profile.h"

#include <GLES3/gl32.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace profile {
namespace {
int g_current = -1;   // the stage whose time runs now, -1 none
uint64_t g_since = 0;  // when it last started running

// Every distinct overlap pair seen since reset(), in first-seen order, for the top list.
OverlapFrequent* g_seen = nullptr;
int g_seen_n = 0, g_seen_cap = 0;

bool same_overlap_pair(const OverlapPair& a, const OverlapPair& b) {
  return a.held_colour == b.held_colour && a.held_depth == b.held_depth &&
         a.held_width == b.held_width && a.held_height == b.held_height &&
         a.new_colour == b.new_colour && a.new_depth == b.new_depth &&
         a.new_width == b.new_width && a.new_height == b.new_height;
}

// Rebuilds overlaps_frequent from g_seen: descending by count, earlier seen first on a tie.
void update_frequent() {
  int picked[kOverlapFrequent];
  overlaps_frequent_n = 0;
  for (int t = 0; t < kOverlapFrequent; ++t) {
    int best = -1;
    for (int i = 0; i < g_seen_n; ++i) {
      bool used = false;
      for (int j = 0; j < t; ++j)
        if (picked[j] == i) used = true;
      if (used) continue;
      if (best < 0 || g_seen[i].count > g_seen[best].count) best = i;
    }
    if (best < 0) break;
    picked[t] = best;
    overlaps_frequent[t] = g_seen[best];
    overlaps_frequent_n = t + 1;
  }
}
struct TallyList {
  struct {
    char key[128];
    uint64_t n;
  } entry[kTallyKeys];
  int used;
  uint64_t total, lost;
} g_tally[kTallies];
}  // namespace

void record(Tally t, const char* format, ...) {
  if (!on) return;
  char key[sizeof g_tally[0].entry[0].key];
  va_list args;
  va_start(args, format);
  vsnprintf(key, sizeof key, format, args);
  va_end(args);
  TallyList& l = g_tally[t];
  ++l.total;
  int i = 0;
  while (i < l.used && strcmp(l.entry[i].key, key) != 0) ++i;
  if (i == kTallyKeys) {
    ++l.lost;
    return;
  }
  if (i == l.used) {
    memcpy(l.entry[i].key, key, sizeof key);
    l.entry[i].n = 0;
    ++l.used;
  }
  ++l.entry[i].n;
}

uint64_t tally(Tally t) { return g_tally[t].total; }

void format_tally(char* buf, unsigned long size, Tally t) {
  static const char* const kName[kTallies] = {"read-backs", "cpu transfers", "screen loads",
                                              "loads cleared in GL", "copies in GL",
                                              "loads uploaded from memory"};
  const TallyList& l = g_tally[t];
  int at = snprintf(buf, size, "%s: %llu", kName[t], (unsigned long long)l.total);
  for (int i = 0; i < l.used && at > 0 && size_t(at) < size; ++i)
    at += snprintf(buf + at, size - size_t(at), "; %llu x %s", (unsigned long long)l.entry[i].n,
                   l.entry[i].key);
  if (l.lost != 0 && at > 0 && size_t(at) < size)
    snprintf(buf + at, size - size_t(at), "; %llu under keys not kept", (unsigned long long)l.lost);
}

bool on = false, finish = false;
uint64_t ns[kStages];
uint64_t count[kStages];
uint64_t query_ns = 0, query_count = 0;
DrawChanges changes;
LoadStat loads[kLoadCauses];
uint64_t fill_scan_bytes_saved = 0, fill_copy_bytes_saved = 0;
uint64_t gl_fills = 0, gl_resizes = 0, gl_asides = 0, gl_source_tiles = 0, gl_own_clears = 0,
         gl_transfer_passes = 0;
uint64_t overlaps[kOverlapKinds];
OverlapFrequent overlaps_frequent[kOverlapFrequent];
int overlaps_frequent_n = 0;

uint64_t tex_slow_ns = 0;
bool tex_mem_each = false;
TexMiss tex_slow[kTexSlowMax];
uint32_t tex_slow_n = 0, tex_slow_lost = 0;

namespace {
MemStat g_mark;  // tex_mem_mark()'s

// The whole of `path` (a /proc file: read until 0) into buf, NUL-ended; its length, -1 failed.
long read_all(const char* path, char* buf, size_t size) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return -1;
  size_t used = 0;
  for (;;) {
    const ssize_t n = read(fd, buf + used, size - 1 - used);
    if (n < 0) {
      close(fd);
      return -1;
    }
    if (n == 0 || used + size_t(n) >= size - 1) {
      used += size_t(n);
      break;
    }
    used += size_t(n);
  }
  close(fd);
  buf[used] = 0;
  return long(used);
}

// The number after "<key>" at the start of a line of `text`, 0 when there is none.
uint64_t field(const char* text, const char* key) {
  const size_t k = strlen(key);
  for (const char* p = text; p != nullptr && *p != 0;) {
    if (strncmp(p, key, k) == 0) return strtoull(p + k, nullptr, 10);
    p = strchr(p, '\n');
    if (p != nullptr) ++p;
  }
  return 0;
}
}  // namespace

void memstat_read(MemStat* m) {
  memset(m, 0, sizeof *m);
  // ASSUMPTION: /proc/vmstat fits in 16384 bytes on both target devices (the RG DS and the RG
  // DS Plus); on the RG DS Plus under Linux 7.2 it measured about 190 lines, under 8 KB, and no
  // measurement exists for the RG DS. read_all() keeps at most 16383 bytes; flips if /proc/vmstat
  // is longer than that on either device, so later fields would read as 0.
  char buf[16384];
  // /proc/pressure/memory: the "some" and "full" lines' total= in us
  // (https://www.kernel.org/doc/html/latest/accounting/psi.html, listed in
  // docs/reference/SOURCES.md).
  if (read_all("/proc/pressure/memory", buf, sizeof buf) <= 0) return;
  const char* full = strstr(buf, "full ");
  const char* some_total = strstr(buf, "total=");
  const char* full_total = full != nullptr ? strstr(full, "total=") : nullptr;
  if (some_total == nullptr || full_total == nullptr) return;
  m->some_us = strtoull(some_total + 6, nullptr, 10);
  m->full_us = strtoull(full_total + 6, nullptr, 10);
  // /proc/vmstat: field names are the ASSUMPTION at MemStat in profile.h; documented fields are
  // on https://man7.org/linux/man-pages/man5/proc_vmstat.5.html (listed in
  // docs/reference/SOURCES.md).
  if (read_all("/proc/vmstat", buf, sizeof buf) <= 0) return;
  m->scan_direct = field(buf, "pgscan_direct ");
  m->steal_direct = field(buf, "pgsteal_direct ");
  m->scan_kswapd = field(buf, "pgscan_kswapd ");
  static const char* const kZones[] = {"allocstall_dma ", "allocstall_dma32 ",
                                       "allocstall_normal ", "allocstall_movable ",
                                       "allocstall_device "};
  for (const char* zone : kZones) m->allocstall += field(buf, zone);
  m->compact_stall = field(buf, "compact_stall ");
  m->majfault = field(buf, "pgmajfault ");
  m->fault = field(buf, "pgfault ");
  m->free_pages = field(buf, "nr_free_pages ");
  m->ok = true;
}

void tex_mem_mark() {
  if (tex_slow_ns != 0 && !tex_mem_each) memstat_read(&g_mark);
}

// The mark as the next slow miss's `before`.
const MemStat& tex_mem_marked() { return g_mark; }

// Thread counters are getrusage(2) RUSAGE_THREAD's ru_minflt, ru_majflt, ru_nvcsw, ru_nivcsw,
// ru_utime and ru_stime (https://man7.org/linux/man-pages/man2/getrusage.2.html); the memory
// counters and their /proc sources are the MemStat comment in profile.h.
void format_tex_miss(char* buf, unsigned long size, const TexMiss& m) {
  int at = snprintf(buf, size,
                    "TEXMISS addr 0x%08x format %u %ux%u levels %u bytes %u: ms total %.3f decode "
                    "%.3f gl %.3f (storage %.3f); thread faults minor %ld major %ld, switches "
                    "voluntary %ld involuntary %ld, ms user %.3f system %.3f; ",
                    m.addr, m.format, m.width, m.height, m.levels, m.bytes,
                    double(m.total_ns) / 1e6, double(m.decode_ns) / 1e6, double(m.gl_ns) / 1e6,
                    double(m.storage_ns) / 1e6, m.minflt, m.majflt, m.nvcsw, m.nivcsw, m.user_ms,
                    m.sys_ms);
  if (at < 0 || size_t(at) >= size) return;
  const MemStat &a = m.before, &b = m.after;
  if (!a.ok || !b.ok) {
    snprintf(buf + at, size - size_t(at), "memory not read");
    return;
  }
  const auto d = [](uint64_t x, uint64_t y) { return (unsigned long long)(y - x); };
  snprintf(buf + at, size - size_t(at),
           "memory %s: psi some %llu full %llu us, pgscan direct %llu kswapd %llu, pgsteal direct "
           "%llu, allocstall %llu, compact_stall %llu, pgfault %llu, pgmajfault %llu, free pages "
           "%llu->%llu",
           m.mem_each ? "since the miss" : "since the mark", d(a.some_us, b.some_us),
           d(a.full_us, b.full_us), d(a.scan_direct, b.scan_direct),
           d(a.scan_kswapd, b.scan_kswapd), d(a.steal_direct, b.steal_direct),
           d(a.allocstall, b.allocstall), d(a.compact_stall, b.compact_stall), d(a.fault, b.fault),
           d(a.majfault, b.majfault), (unsigned long long)a.free_pages,
           (unsigned long long)b.free_pages);
}

uint64_t now_ns() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

void record_load(LoadCause cause, bool depth, uint64_t bytes) {
  if (!on) return;
  loads[cause].count++;
  (depth ? loads[cause].depth_bytes : loads[cause].colour_bytes) += bytes;
}

void record_overlap(OverlapKind kind, const OverlapPair& pair) {
  if (!on) return;
  ++overlaps[kind];
  int found = -1;
  for (int i = 0; i < g_seen_n; ++i)
    if (same_overlap_pair(g_seen[i].pair, pair)) {
      found = i;
      break;
    }
  if (found >= 0) {
    ++g_seen[found].count;
  } else {
    if (g_seen_n == g_seen_cap) {
      const int cap = g_seen_cap == 0 ? 16 : g_seen_cap * 2;
      OverlapFrequent* grown = static_cast<OverlapFrequent*>(
          realloc(g_seen, size_t(cap) * sizeof *grown));
      if (grown != nullptr) {
        g_seen = grown;
        g_seen_cap = cap;
      }
    }
    if (g_seen_n < g_seen_cap) {
      g_seen[g_seen_n].pair = pair;
      g_seen[g_seen_n].count = 1;
      ++g_seen_n;
    }
  }
  update_frequent();
}

void reset() {
  memset(ns, 0, sizeof ns);
  memset(count, 0, sizeof count);
  memset(g_tally, 0, sizeof g_tally);
  query_ns = query_count = 0;
  memset(&changes, 0, sizeof changes);
  memset(loads, 0, sizeof loads);
  fill_scan_bytes_saved = fill_copy_bytes_saved = 0;
  gl_fills = gl_resizes = gl_asides = gl_source_tiles = gl_own_clears = gl_transfer_passes = 0;
  memset(overlaps, 0, sizeof overlaps);
  memset(overlaps_frequent, 0, sizeof overlaps_frequent);
  overlaps_frequent_n = 0;
  free(g_seen);
  g_seen = nullptr;
  g_seen_n = g_seen_cap = 0;
}

const char* load_cause_name(LoadCause cause) {
  static const char* const kName[kLoadCauses] = {"first", "evict", "overlap", "write",
                                                 "invalidate", "aside"};
  return kName[cause];
}

void format_loads(char* buf, unsigned long size) {
  int at = snprintf(buf, size, "loads:");
  for (int i = 0; i < kLoadCauses && at > 0 && size_t(at) < size; ++i)
    at += snprintf(buf + at, size - size_t(at),
                   "%s %s %llu (%llu colour, %llu depth bytes)", i == 0 ? "" : ",", load_cause_name(static_cast<LoadCause>(i)),
                   (unsigned long long)loads[i].count,
                   (unsigned long long)loads[i].colour_bytes,
                   (unsigned long long)loads[i].depth_bytes);
  if (at > 0 && size_t(at) < size)
    snprintf(buf + at, size - size_t(at), "; fills in GL %llu, resized in GL %llu, set aside in GL %llu",
             (unsigned long long)gl_fills, (unsigned long long)gl_resizes,
             (unsigned long long)gl_asides);
}

void format_overlaps(char* buf, unsigned long size) {
  static const char* const kName[kOverlapKinds] = {"resized", "colour-same", "depth-same",
                                                   "crossed", "partial"};
  int at = snprintf(buf, size, "overlaps:");
  for (int i = 0; i < kOverlapKinds && at > 0 && size_t(at) < size; ++i)
    at += snprintf(buf + at, size - size_t(at), "%s %s %llu", i == 0 ? "" : ",", kName[i],
                   (unsigned long long)overlaps[i]);
  if (at > 0 && size_t(at) < size)
    at += snprintf(buf + at, size - size_t(at), "; frequent:%s",
                   overlaps_frequent_n == 0 ? " none" : "");
  for (int i = 0; i < overlaps_frequent_n && at > 0 && size_t(at) < size; ++i) {
    const OverlapPair& p = overlaps_frequent[i].pair;
    at += snprintf(buf + at, size - size_t(at),
                   "%s (held 0x%08X 0x%08X %ux%u -> new 0x%08X 0x%08X %ux%u) %llu",
                   i == 0 ? "" : ",", p.held_colour, p.held_depth, p.held_width, p.held_height,
                   p.new_colour, p.new_depth, p.new_width, p.new_height,
                   (unsigned long long)overlaps_frequent[i].count);
  }
}

void format_changes(char* buf, unsigned long size) {
  static const char* const kName[kChanges] = {"pass",    "target",  "program", "texture",
                                              "format",  "uniform", "state"};
  const DrawChanges& c = changes;
  auto us = [](uint64_t ns, uint64_t n) { return n != 0 ? double(ns) / 1e3 / double(n) : 0.0; };
  int at = snprintf(buf, size, "%llu draws, changed:", (unsigned long long)c.draws);
  for (int i = 0; i < kChanges && at > 0 && size_t(at) < size; ++i)
    at += snprintf(buf + at, size - size_t(at), " %s %llu (%.1f us)", kName[i],
                   (unsigned long long)c.changed[i], us(c.call_ns[i], c.changed[i]));
  if (at > 0 && size_t(at) < size)
    at += snprintf(buf + at, size - size_t(at),
                   "; none %llu (%.1f us), mergeable %llu, same arrays %llu; call us %.1f; masks",
                   (unsigned long long)c.none, us(c.none_ns, c.none),
                   (unsigned long long)c.mergeable, (unsigned long long)c.same_arrays,
                   us(c.all_ns, c.draws));
  // The six most frequent sets of items changed (bit i = Change i).
  bool shown[1u << kChanges] = {};
  for (int top = 0; top < 6 && at > 0 && size_t(at) < size; ++top) {
    uint32_t best = 0;
    bool any = false;
    for (uint32_t m = 0; m < (1u << kChanges); ++m)
      if (!shown[m] && c.masks[m] != 0 && (!any || c.masks[m] > c.masks[best])) best = m, any = true;
    if (!any) break;
    shown[best] = true;
    at += snprintf(buf + at, size - size_t(at), " %02X:%llu/%.1f", best,
                   (unsigned long long)c.masks[best], us(c.mask_ns[best], c.masks[best]));
  }
  // The names of the uniform slots format_changes() prints.
  static const char* const kUniform[DrawChanges::kUniformSlots] = {
      "c",    "b",     "depth", "const",     "sampler0", "sampler1",  "sampler2",
      "bias", "border", "border-axes", "fog-colour", "fog-lut", "alpha-ref", "tag-value",
      "tag-map", "buffer", "lit", "light", "spec", "lut-d0", "lut-fr",
      "atten", "lut-da"};
  if (at > 0 && size_t(at) < size)
    at += snprintf(buf + at, size - size_t(at), "; sends c %llu (vec4 %llu span %llu)",
                   (unsigned long long)c.sends[0], (unsigned long long)c.c_vec4,
                   (unsigned long long)c.c_span);
  for (int u = 1; u < DrawChanges::kUniformSlots && at > 0 && size_t(at) < size; ++u)
    at += snprintf(buf + at, size - size_t(at), " %s %llu", kUniform[u],
                   (unsigned long long)c.sends[u]);
  if (at > 0 && size_t(at) < size)
    snprintf(buf + at, size - size_t(at), "; instances %llu in %llu calls",
             (unsigned long long)c.joined, (unsigned long long)c.instanced);
}

void gpu_wait() {
  if (!on || !finish) return;
  Scope s(kGpuWait);
  glFinish();
}

void gpu_done() {
  if (on && finish) glFinish();
}

Scope::Scope(Stage s) {
  if (!on) return;
  const uint64_t t = now_ns();
  if (g_current >= 0) ns[g_current] += t - g_since;
  previous_ = g_current;
  g_current = s;
  ++count[s];
  g_since = t;
  active_ = true;
}

Scope::~Scope() {
  if (!active_) return;
  const uint64_t t = now_ns();
  ns[g_current] += t - g_since;
  g_current = previous_;
  g_since = t;
}

}  // namespace profile
