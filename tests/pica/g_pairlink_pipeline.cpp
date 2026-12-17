// The pair thread (runtime/pica/replay/pairlink.h) and the pending pairs of the linked programs
// through pipeline::Pipeline (fshader.h set_pair_queue) under timings the draws do not choose.
// g_linked draws its pairs
// pending and linked with prelink_pair called between draws on the render thread; here:
// 1. a pair saved inside the queue call itself (a pair thread faster than the draw that queued
//    it): the next hit of each key draws with the linked program;
// 2. a pending held draw whose instanced variant is linked, then its pair saved, then a new
//    pending pair's runs of repeats: the retired pipeline's name is not handed out again, so the
//    new pair's held draw does not find the old one's variant (pipeline.h Variant::of);
// 3. the real thread, linking while the draws go on (no wait between links, then 3 ms before
//    each): block by block - runs of repeats, single draws, a counter-free mix - each block's
//    picture equals the lever-off picture of the same block, no draw links a pair, and once the
//    thread is done every pair is drawn linked;
// 4. stop() while a link is in flight: it waits for that link and drops the rest, every pair
//    queued is counted once (linked, failed or dropped), a saved file per linked pair; a queue()
//    after stop() is ignored, a second start() is refused;
// 5. every pair's binary file corrupt (truncated, or a whole header over bytes the driver
//    refuses) with the thread running: the picture is still the lever-off one, no draw links.
// 6. two program caches asking for one pair: it is queued and linked once.
// Each case's picture is compared with the lever-off draws of the same sequence.
#include <GLES3/gl32.h>
#include <EGL/egl.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <initializer_list>

#include "combiner.h"
#include "egl.h"
#include "fshader.h"
#include "pairlink.h"
#include "pipeline.h"
#include "vsh_test.h"
#include "vshader.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
constexpr uint32_t kColour = 0x18020000, kDepth = 0x18100000;
constexpr uint32_t kBufW = 240, kBufH = 320;

uint32_t f24(float f) {
  uint32_t b;
  memcpy(&b, &f, 4);
  if ((b & 0x7FFFFFFF) == 0) return 0;
  return (b >> 31) << 23 | (((b >> 23) & 0xFF) - 127 + 63) << 16 | ((b >> 7) & 0xFFFF);
}

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

// The setup: vertex program ADD o0, c20, v0; MOV o1, v1; END, one quad 8 pixels wide in
// the first 12-pixel cell of a 240x320 RGBA8 buffer, its vertex colour red; blend One, Zero; no
// depth test or write.
void setup(pica::Gpu& g, pipeline::Pipeline& p) {
  const uint32_t regs[][2] = {
      {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | (kBufH - 1) << 12 | kBufW},
      {0x06E, 1u << 24 | (kBufH - 1) << 12 | kBufW}, {0x11D, kColour >> 3}, {0x11C, kDepth >> 3},
      {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
      {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
      {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
      {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
      {0x041, f24(float(kBufW) / 2)}, {0x043, f24(float(kBufH) / 2)}, {0x04C, 0}, {0x06D, 1},
      {0x107, 0x0F00}, {0x100, 0x00E40100}, {0x101, 0x01010000}};
  g.set_renderer(&p);
  for (const auto& r : regs) put(g, r[0], r[1]);
  const uint32_t code[] = {f1(kAdd, o(0), c(20), v(0), 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  uniform(g, 3, 0, 0, 0, 1);
  config(g, 0, 0, 2, kMap);
  for (uint32_t i = 1; i < 6; ++i) {
    const uint32_t b = pica::texenv_reg(i), v[5] = {0x0FFF0FFF, 0, 0, 0, 0};
    for (uint32_t k = 0; k < 5; ++k) put(g, b + k, v[k]);
  }
  const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
  const float x0 = -1.0f + 4.25f / 120.0f, x1 = -1.0f + 12.25f / 120.0f;
  const float y0 = -1.0f + 4.25f / 160.0f, y1 = -1.0f + 12.25f / 160.0f;
  const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
  float vertex[4][8];
  for (uint32_t k = 0; k < 4; ++k) {
    const float vx[8] = {xs[k], ys[k], -0.5f, 1, 1, 0, 0, 1};
    memcpy(vertex[k], vx, sizeof vx);
  }
  memcpy(vram + (0x18010100 - pica::kVramPhysical), index, sizeof index);
  memcpy(vram + (0x18010200 - pica::kVramPhysical), vertex, sizeof vertex);
}

// Program A the constant colour (Replace), program B the constant times the vertex colour
// (Modulate): two fragment sources of one vertex shader, each with an instanced variant.
struct Draw {
  bool b;
  uint32_t constant;
  uint32_t cell;  // c20 puts the quad into cell `cell` (20 a row)
};

uint32_t colour_of(const Draw& d) { return d.b ? d.constant & 0xFF0000FFu : d.constant; }

bool draw(pica::Gpu& g, const Draw& d) {
  const uint32_t s = pica::texenv_reg(0);
  put(g, s, 0x000E000Eu);
  put(g, s + 2, d.b ? 0x00010001u : 0);
  put(g, s + 3, d.constant);
  uniform(g, 20, float(d.cell % 20) * 24.0f / 240.0f, float(d.cell / 20) * 24.0f / 320.0f, 0, 0);
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
  return g.status().stop == pica::Stop::kNone;
}

uint64_t fnv(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325u;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3u;
  return h;
}

// One pipeline under the lever or not, drawing named sequences and reading the picture back.
struct Run {
  targets::Targets tg{vram};
  pipeline::Pipeline p{tg, vram, fcram};
  pica::Gpu g;
  bool ok = true;
  explicit Run(bool linked) {
    // The single held draw (kLeverSingle) on both: the slots hold repeats only with linked
    // programs, so their instanced calls would differ by path; g_slots covers the slots.
    pipeline::levers = (linked ? 0 : pipeline::kLeverSeparable) | pipeline::kLeverSingle;
    p.hold_repeats();
    setup(g, p);
  }
  ~Run() { pipeline::levers = 0; }
  void seq(const Draw* d, uint32_t n) {
    for (uint32_t i = 0; i < n && ok; ++i) ok = draw(g, d[i]);
  }
  void flush() { ok = ok && p.draw_held(); }
  void pixels(uint8_t* px) {
    flush();
    glReadPixels(0, 0, GLsizei(kBufW), GLsizei(kBufH), GL_RGBA, GL_UNSIGNED_BYTE, px);
    ok = ok && glGetError() == GL_NO_ERROR;
  }
};

// The cells (the last draw into each) whose centre pixel is not that draw's colour.
uint32_t wrong_cells(const uint8_t* px, const Draw* draws, uint32_t n) {
  uint32_t wrong = 0;
  for (uint32_t i = 0; i < n; ++i) {
    bool last = true;
    for (uint32_t j = i + 1; j < n; ++j) last &= draws[j].cell != draws[i].cell;
    if (!last) continue;
    const uint32_t x = 8 + 12 * (draws[i].cell % 20), y = 8 + 12 * (draws[i].cell / 20);
    uint32_t got;
    memcpy(&got, px + 4 * (y * kBufW + x), 4);
    if (got != colour_of(draws[i])) {
      if (wrong < 3) printf("cell %u: %08x, want %08x\n", draws[i].cell, got, colour_of(draws[i]));
      ++wrong;
    }
  }
  return wrong;
}

uint32_t g_draw_links = 0;
void count_links(const char* stage, uint64_t, uint64_t, double) {
  if (strcmp(stage, "linked") == 0) ++g_draw_links;
}

// Case 1's queue: the pair saved before the queue call returns.
uint32_t g_sync_saved = 0;
void save_now(uint64_t key, const char* vertex, const char* fragment) {
  if (fshader::prelink_pair(key, vertex, fragment) == fshader::Prelinked::kLinked) ++g_sync_saved;
}

// Case 2's queue: what was queued, saved on demand.
struct Queued {
  uint64_t key;
  char *vertex, *fragment;
};
Queued g_q[8];
uint32_t g_nq = 0;
void record(uint64_t key, const char* vertex, const char* fragment) {
  if (g_nq < 8) g_q[g_nq++] = {key, strdup(vertex), strdup(fragment)};
}
bool save_q(uint32_t i) {
  return i < g_nq &&
         fshader::prelink_pair(g_q[i].key, g_q[i].vertex, g_q[i].fragment) == fshader::Prelinked::kLinked;
}

// Cases 3-5's queue: the pair thread's, each key recorded (render thread only).
uint64_t g_keys[16];
uint32_t g_nkeys = 0;
void forward(uint64_t key, const char* vertex, const char* fragment) {
  bool seen = false;
  for (uint32_t i = 0; i < g_nkeys; ++i) seen |= g_keys[i] == key;
  if (!seen && g_nkeys < 16) g_keys[g_nkeys++] = key;
  pairlink::queue(key, vertex, fragment);
}
void key_path(char* path, size_t size, const char* dir, uint64_t key) {
  snprintf(path, size, "%s/%016llx.bin", dir, (unsigned long long)key);
}
// The recorded pairs whose binary file is in `dir`.
uint32_t pair_files(const char* dir) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < g_nkeys; ++i) {
    char path[320];
    key_path(path, sizeof path, dir, g_keys[i]);
    n += access(path, F_OK) == 0;
  }
  return n;
}

void make_dir(char* dir) { CHECK(mkdtemp(dir) != nullptr); }
void remove_dir(const char* dir) {
  char cmd[96];
  snprintf(cmd, sizeof cmd, "rm -r %s", dir);
  CHECK(system(cmd) == 0);
}
// Case 3's block `k`: A's run of repeats, a B, B's run of repeats, an A; colours from k.
uint32_t block(uint32_t k, Draw* d) {
  uint32_t n = 0;
  const uint32_t a = 0xFF000000u | (k * 37u & 0xFF) << 8 | (255 - (k * 11u & 0xFF)) << 16;
  const uint32_t b = 0xFF000000u | (k * 53u & 0xFF) << 8 | 0x80u;
  for (uint32_t i = 0; i < 6; ++i) d[n++] = {false, a, i};
  d[n++] = {true, b ^ 0x00004000u, 20};
  for (uint32_t i = 0; i < 6; ++i) d[n++] = {true, b, 40 + i};
  d[n++] = {false, a ^ 0x00400000u, 60};
  return n;
}

// Case 3: the real pair thread with `delay_ms` before each link. Returns the blocks drawn.
uint32_t threaded(uint32_t delay_ms, const char* dir) {
  static uint64_t on_hash[40000];
  static uint8_t px[kBufW * kBufH * 4];
  fshader::set_binary_dir(dir);
  fshader::set_link_log(count_links);
  g_draw_links = 0;
  char why[128] = "";
  const bool started = pairlink::start(eglGetCurrentDisplay(), delay_ms, why, sizeof why);
  if (!started) printf("no pair thread: %s\n", why);
  CHECK(started);
  g_nkeys = 0;
  fshader::set_pair_queue(forward);
  uint32_t blocks = 0, extra = 0, pending_mid = 0;
  {
    Run on(true);
    Draw d[16];
    const double t0 = now_ms();
    // Until the thread has saved every pair queued, then three blocks more (each key hit again).
    while (blocks < 40000 && extra < 3 && now_ms() - t0 < 120000) {
      const uint32_t n = block(blocks, d);
      on.seq(d, n);
      on.pixels(px);
      CHECK(on.ok);
      on_hash[blocks++] = fnv(px, sizeof px);
      if (on.p.programs().pending() != 0) ++pending_mid;
      const pairlink::Counts c = pairlink::counts();
      if (c.queued == 4 && c.linked + c.failed == 4) ++extra;
      else usleep(500);  // the thread runs at nice 19: leave it the core on a loaded host
    }
    fshader::set_pair_queue(nullptr);
    pairlink::stop();
    const pairlink::Counts c = pairlink::counts();
    printf("thread (delay %u ms): %u blocks, %u with a pair pending; %u queued, %u linked off the "
           "render thread, %u failed, %u dropped; %u loaded late, %u pending at the end, %u linked "
           "by a draw\n",
           delay_ms, blocks, pending_mid, c.queued, c.linked, c.failed, c.dropped,
           on.p.programs().linked_late(), on.p.programs().pending(), g_draw_links);
    CHECK(extra == 3 && c.queued == 4 && c.linked == 4 && c.failed == 0 && c.dropped == 0);
    CHECK(g_draw_links == 0 && on.p.programs().linked_late() == 4 && on.p.programs().pending() == 0);
    CHECK(pending_mid > 0);  // at least one block drew a pair pending
  }
  fshader::set_link_log(nullptr);
  fshader::set_binary_dir(nullptr);
  {
    Run off(false);
    Draw d[16];
    for (uint32_t k = 0; k < blocks; ++k) {
      const uint32_t n = block(k, d);
      off.seq(d, n);
      off.pixels(px);
      CHECK(off.ok);
      if (fnv(px, sizeof px) != on_hash[k]) {
        printf("block %u: the lever's picture differs from the lever-off one\n", k);
        CHECK(false);
      }
      if (k == blocks - 1) CHECK(wrong_cells(px, d, n) == 0);
    }
  }
  return blocks;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  CHECK(vshader::instance_slots() >= 2);
  static uint8_t on_px[kBufW * kBufH * 4], off_px[kBufW * kBufH * 4];

  // 1. A, B, A, B, each pair saved inside its queue call: the second A and the second B are
  // drawn with their linked programs (2 loaded late), none pending.
  {
    char dir[] = "/tmp/g_pairlink.XXXXXX";
    make_dir(dir);
    fshader::set_binary_dir(dir);
    fshader::set_pair_queue(save_now);
    const Draw draws[4] = {{false, 0xFF00FF00u, 0}, {true, 0xFF00FF80u, 1},
                           {false, 0xFFFF0000u, 2}, {true, 0xFF0040C0u, 3}};
    uint32_t late = 0, pending = 0;
    {
      Run on(true);
      on.seq(draws, 4);
      on.pixels(on_px);
      CHECK(on.ok);
      late = on.p.programs().linked_late(), pending = on.p.programs().pending();
    }
    fshader::set_pair_queue(nullptr);
    fshader::set_binary_dir(nullptr);
    {
      Run off(false);
      off.seq(draws, 4);
      off.pixels(off_px);
      CHECK(off.ok);
    }
    printf("saved in the queue call: %u saved, %u loaded late, %u pending; %s\n", g_sync_saved,
           late, pending, memcmp(on_px, off_px, sizeof on_px) == 0 ? "same picture" : "DIFFERENT");
    CHECK(g_sync_saved == 2 && late == 2 && pending == 0);
    CHECK(memcmp(on_px, off_px, sizeof on_px) == 0 && wrong_cells(on_px, draws, 4) == 0);
    remove_dir(dir);
  }

  // 2. A's repeats pending (A and its variant queued), A's variant saved, A's repeats again (a
  // pending held draw with a linked variant: kept, of A's pipeline), A saved, one A (A's entry
  // linked, its pipeline retired), then B's repeats, a new pending pair: its pipeline is not A's
  // old name, so B's held draw is not given A's variant.
  {
    char dir[] = "/tmp/g_pairlink.XXXXXX";
    make_dir(dir);
    fshader::set_binary_dir(dir);
    fshader::set_pair_queue(record);
    g_nq = 0;
    Draw p1[6], p2[6], p4[6];
    for (uint32_t i = 0; i < 6; ++i) {
      p1[i] = {false, 0xFF00FF00u, i};
      p2[i] = {false, 0xFFFF0000u, 20 + i};
      p4[i] = {true, 0xFF00FFC0u, 60 + i};
    }
    const Draw p3 = {false, 0xFF0000FFu, 40};
    Draw all[19];
    memcpy(all, p1, sizeof p1), memcpy(all + 6, p2, sizeof p2), all[12] = p3;
    memcpy(all + 13, p4, sizeof p4);
    bool saved = true;
    uint64_t calls_on = 0;
    {
      Run on(true);
      on.seq(p1, 6), on.flush();
      saved &= save_q(1);  // A's instanced pair (queued second)
      on.seq(p2, 6), on.flush();
      saved &= save_q(0);  // A's pair
      on.seq(&p3, 1), on.flush();
      on.seq(p4, 6);
      on.pixels(on_px);
      CHECK(on.ok);
      calls_on = on.p.instanced_calls();
    }
    fshader::set_pair_queue(nullptr);
    fshader::set_binary_dir(nullptr);
    uint64_t calls_off = 0;
    {
      Run off(false);
      off.seq(p1, 6), off.flush();
      off.seq(p2, 6), off.flush();
      off.seq(&p3, 1), off.flush();
      off.seq(p4, 6);
      off.pixels(off_px);
      CHECK(off.ok);
      calls_off = off.p.instanced_calls();
    }
    const uint32_t wrong = wrong_cells(on_px, all, 19);
    printf("retired pipeline: %u queued, %llu and %llu instanced calls, %u cells wrong; %s\n", g_nq,
           (unsigned long long)calls_on, (unsigned long long)calls_off, wrong,
           memcmp(on_px, off_px, sizeof on_px) == 0 ? "same picture" : "DIFFERENT");
    CHECK(saved && g_nq == 4 && calls_on == 3 && calls_off == 3);
    CHECK(wrong == 0 && memcmp(on_px, off_px, sizeof on_px) == 0);
    for (uint32_t i = 0; i < g_nq; ++i) free(g_q[i].vertex), free(g_q[i].fragment);
    remove_dir(dir);
  }

  // 3. The real thread, at once and with 3 ms before each link.
  char dir3[] = "/tmp/g_pairlink.XXXXXX";
  uint64_t g_keys3[4];
  for (uint32_t delay : {0u, 3u, 20u}) {
    char dir[] = "/tmp/g_pairlink.XXXXXX";
    make_dir(dir);
    threaded(delay, dir);
    CHECK(g_nkeys == 4 && pair_files(dir) == 4);
    if (delay != 3) {
      remove_dir(dir);
    } else {
      memcpy(dir3, dir, sizeof dir);  // case 5 corrupts its pairs' binaries
      memcpy(g_keys3, g_keys, sizeof g_keys3);
    }
  }

  // 4. stop() with a link in flight: the thread is up (one pair linked), then three more pairs
  // queued and stop() called while the first of them waits out its delay. Every pair counted
  // once, a file per linked one, stop() bounded; then queue() and start() after it.
  {
    char dir[] = "/tmp/g_pairlink.XXXXXX";
    make_dir(dir);
    fshader::set_binary_dir(dir);
    char why4[128] = "";
    CHECK(pairlink::start(eglGetCurrentDisplay(), 300, why4, sizeof why4));
    CHECK(!pairlink::start(eglGetCurrentDisplay(), 0, why4, sizeof why4));  // runs already
    g_nkeys = 0;
  fshader::set_pair_queue(forward);
    pairlink::Counts c = {};
    double stop_ms = 0;
    {
      Run on(true);
      const Draw a = {false, 0xFF00FF00u, 0};
      on.seq(&a, 1), on.flush();
      const double t0 = now_ms();
      while (pairlink::counts().linked == 0 && now_ms() - t0 < 20000) usleep(10000);
      CHECK(pairlink::counts().linked == 1);
      Draw more[6];
      for (uint32_t i = 0; i < 3; ++i) more[i] = {false, 0xFFFF0000u, 20 + i};
      for (uint32_t i = 3; i < 6; ++i) more[i] = {true, 0xFF00FFC0u, 40 + i};
      on.seq(more, 6), on.flush();
      CHECK(on.ok);
      usleep(150000);
      fshader::set_pair_queue(nullptr);
      const double t1 = now_ms();
      pairlink::stop();
      stop_ms = now_ms() - t1;
      c = pairlink::counts();
    }
    const uint32_t files = pair_files(dir);
    printf("stop in flight: %u queued, %u linked, %u failed, %u dropped, %u files, stop %.0f ms\n",
           c.queued, c.linked, c.failed, c.dropped, files, stop_ms);
    CHECK(c.queued == 4 && c.linked + c.failed + c.dropped == 4 && c.dropped >= 2);
    CHECK(files == c.linked && stop_ms < 10000);
    pairlink::queue(1, "x", "y");  // after stop(): nothing
    CHECK(pairlink::counts().queued == 4);
    pairlink::stop();  // a second stop() is nothing
    fshader::set_binary_dir(nullptr);
    remove_dir(dir);
  }

  // 5. Case 3's binaries all corrupt (two truncated after their header, two a whole header
  // over bytes no driver takes), the thread running: the lever-off picture, no draw links.
  {
    char paths[4][320];
    const uint32_t n = 4;
    for (uint32_t i = 0; i < n; ++i) key_path(paths[i], sizeof paths[i], dir3, g_keys3[i]);
    for (uint32_t i = 0; i < n; ++i) {
      if (i < 2) {
        CHECK(truncate(paths[i], 20) == 0);
      } else {
        const int fd = open(paths[i], O_RDWR);
        CHECK(fd >= 0);
        uint8_t junk[64];
        memset(junk, 0x5A, sizeof junk);
        CHECK(pwrite(fd, junk, sizeof junk, 16) == ssize_t(sizeof junk));
        close(fd);
      }
    }
    fshader::set_binary_dir(dir3);
    fshader::set_link_log(count_links);
    g_draw_links = 0;
    char why5[128] = "";
    CHECK(pairlink::start(eglGetCurrentDisplay(), 0, why5, sizeof why5));
    g_nkeys = 0;
  fshader::set_pair_queue(forward);
    Draw d[16];
    uint32_t total = 0;
    static uint64_t hashes[40];
    {
      Run on(true);
      for (uint32_t k = 0; k < 40; ++k) {
        const uint32_t m = block(k, d);
        on.seq(d, m);
        on.pixels(on_px);
        CHECK(on.ok);
        hashes[k] = fnv(on_px, sizeof on_px);
        if (k == 20) usleep(100000);  // the thread has had its turn at every pair
      }
      total = on.p.programs().pending();
    }
    fshader::set_pair_queue(nullptr);
    pairlink::stop();
    fshader::set_link_log(nullptr);
    fshader::set_binary_dir(nullptr);
    const pairlink::Counts c = pairlink::counts();
    uint32_t differ = 0;
    {
      Run off(false);
      for (uint32_t k = 0; k < 40; ++k) {
        const uint32_t m = block(k, d);
        off.seq(d, m);
        off.pixels(off_px);
        CHECK(off.ok);
        differ += fnv(off_px, sizeof off_px) != hashes[k];
      }
    }
    printf("corrupt binaries: %u queued, %u linked off the render thread, %u failed; %u pending "
           "at the end, %u linked by a draw, %u of 40 blocks differ\n",
           c.queued, c.linked, c.failed, total, g_draw_links, differ);
    CHECK(c.queued == 4 && g_draw_links == 0 && differ == 0);
    remove_dir(dir3);
  }

  // 6. Two pipelines (two program caches) asking for one pair while the thread waits out its
  // delay: the pair is queued once, linked once.
  {
    char dir[] = "/tmp/g_pairlink.XXXXXX";
    make_dir(dir);
    fshader::set_binary_dir(dir);
    char why6[128] = "";
    CHECK(pairlink::start(eglGetCurrentDisplay(), 200, why6, sizeof why6));
    g_nkeys = 0;
    fshader::set_pair_queue(forward);
    {
      const Draw a = {false, 0xFF00FF00u, 0};
      Run first(true);
      first.seq(&a, 1), first.flush();
      Run second(true);
      second.seq(&a, 1), second.flush();
      CHECK(first.ok && second.ok);
    }
    fshader::set_pair_queue(nullptr);
    pairlink::stop();
    const pairlink::Counts c = pairlink::counts();
    printf("two caches, one pair: %u queued, %u linked, %u dropped\n", c.queued, c.linked, c.dropped);
    CHECK(g_nkeys == 1 && c.queued == 1 && c.linked + c.dropped == 1);
    fshader::set_binary_dir(nullptr);
    remove_dir(dir);
  }

  CHECK(glGetError() == GL_NO_ERROR);
  return pass("pairlink_pipeline");
}
