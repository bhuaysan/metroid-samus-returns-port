// The pair thread (runtime/pica/replay/pairlink.h) and the pending pairs of the linked programs
// (fshader.h set_pair_queue) under timings the draws do not choose. g_linked draws its pairs
// pending and linked with prelink_pair called between draws on the render thread; here:
// 1. a pair saved inside the queue call itself (a pair thread faster than the draw that queued
//    it): the next hit of each key draws with the linked program;
// 2. a pending draw whose instanced variant is linked, then its pair saved, then a new pending
//    pair's repeats: the pending entries keep their separable pipelines while their binaries
//    arrive, and the new pair is drawn with its own pipeline until linked (fshader.h
//    Cache::refresh);
// 3. the real thread, linking while the draws go on (no wait between links, then 3 ms and 20 ms
//    before each): block by block - runs of repeats, single draws, a counter-free mix - each
//    block's picture equals the separable picture of the same block, no draw links a pair, and
//    once the thread is done every pair is drawn linked;
// 4. stop() while a link is in flight: it waits for that link and drops the rest, every pair
//    queued is counted once (linked, failed or dropped), a saved file per linked pair; a queue()
//    after stop() is ignored, a second start() is refused;
// 5. every pair's binary file corrupt (truncated, or a whole header over bytes the driver
//    refuses) with the thread running: the picture is still the separable one, no draw links;
// 6. two program caches asking for one pair: it is queued and linked once.
// Each case's picture is compared with the separable draws of the same sequence.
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
#include "fshader_test.h"
#include "pairlink.h"
#include "vsh_test.h"
#include "vshader.h"

using namespace vt;

namespace {

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

// Vertex program ADD o0, c20, v0; MOV o1, v1; END; stages 1-5 pass the previous stage's colour
// on.
void setup(pica::Gpu& g) {
  const uint32_t code[] = {f1(kAdd, o(0), c(20), v(0), 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  uniform(g, 3, 0, 0, 0, 1);
  config(g, 0, 0, 2, kMap);
  for (uint32_t i = 1; i < 6; ++i) {
    const uint32_t b = pica::texenv_reg(i), v[5] = {0x0FFF0FFF, 0, 0, 0, 0};
    for (uint32_t k = 0; k < 5; ++k) put(g, b + k, v[k]);
  }
}

// Program A the constant colour (Replace), program B the constant times the vertex colour
// (Modulate): two fragment sources of one vertex shader, each with an instanced variant.
struct Draw {
  bool b;
  uint32_t constant;
  uint32_t cell;  // c20 puts the quad into cell `cell` (20 a row)
};

uint32_t colour_of(const Draw& d) { return d.b ? d.constant & 0xFF0000FFu : d.constant; }

void program(pica::Gpu& g, bool b, uint32_t constant) {
  const uint32_t s = pica::texenv_reg(0);
  put(g, s, 0x000E000Eu);
  put(g, s + 2, b ? 0x00010001u : 0);
  put(g, s + 3, constant);
}

// One cache pair and its draws on a canvas, in linked or separable mode. A run of consecutive
// draws that differ only in c20 is drawn as one instanced call through the variant of the
// vertex shader; the base program is looked up first, as a draw of the run would.
struct Runner {
  vshader::Cache vc;
  fshader::Cache fc;
  pica::Gpu g;
  ft::Canvas& canvas;
  bool linked;
  pica::Draw d = {};
  uint32_t base_shader = 0, variant_shader = 0, inputs = 0, slots = 0;
  uint64_t instanced_calls = 0;

  Runner(ft::Canvas& c, bool linked_) : canvas(c), linked(linked_) {
    d.depth_scale = -1.0f;
    d.depth_offset = 0.0f;
    vc.set_lazy(fshader::binary_dir_set());
    setup(g);
    pica::VshConfig v;
    CHECK(pica::vsh_config(g, &v) == pica::kNumRegs);
    CHECK(vc.get(g, v, &base_shader, &inputs) == pica::kNumRegs);
    slots = vshader::instance_slots();
    if (slots != 0) {
      CHECK(vc.get(g, v, &variant_shader, &inputs, slots) == pica::kNumRegs);
      CHECK(vc.instances(variant_shader) == slots);
    }
  }

  bool make(uint32_t shader, bool b, uint32_t constant, pica::VshConfig* v, pica::Combiner* c,
            fshader::Program* p) {
    program(g, b, constant);
    if (pica::vsh_config(g, v) != pica::kNumRegs || pica::combiner_config(g, c) != pica::kNumRegs)
      return false;
    return fc.get(*c, *v, shader, nullptr, p, 1, pica::kCountNone, &vc, linked) ==
           pica::kNumRegs;
  }

  bool seq(const Draw* draws, uint32_t n) {
    bool ok = true;
    for (uint32_t i = 0; i < n && ok;) {
      uint32_t j = i + 1;
      while (j < n && draws[j].b == draws[i].b && draws[j].constant == draws[i].constant) ++j;
      uniform(g, 20, float(draws[i].cell % 20) * 24.0f / 240.0f,
              float(draws[i].cell / 20) * 24.0f / 320.0f, 0, 0);
      pica::VshConfig v;
      pica::Combiner c;
      fshader::Program p;
      if (!make(base_shader, draws[i].b, draws[i].constant, &v, &c, &p)) {
        ok = false;
        break;
      }
      if (j - i == 1) {
        ok = canvas.draw(p, v, c, d);
      } else {
        if (slots == 0) {
          ok = false;
          break;
        }
        pica::VshConfig vv;
        pica::Combiner cv;
        fshader::Program vp;
        if (!make(variant_shader, draws[i].b, draws[i].constant, &vv, &cv, &vp)) {
          ok = false;
          break;
        }
        float* block =
            static_cast<float*>(calloc(size_t(slots) * pica::kFloatUniforms * 4, sizeof(float)));
        if (block == nullptr) {
          ok = false;
          break;
        }
        for (uint32_t k = i; k < j; ++k) {
          float (*row)[4] =
              reinterpret_cast<float (*)[4]>(block) + size_t(k - i) * pica::kFloatUniforms;
          memcpy(row, vv.c, sizeof vv.c);
          row[20][0] = float(draws[k].cell % 20) * 24.0f / 240.0f;
          row[20][1] = float(draws[k].cell / 20) * 24.0f / 320.0f;
          row[20][2] = 0.0f;
          row[20][3] = 0.0f;
        }
        ok = canvas.draw_instanced(vp, vv, cv, d, block, slots, j - i);
        free(block);
        ++instanced_calls;
      }
      i = j;
    }
    return ok && glGetError() == GL_NO_ERROR;
  }

  bool pixels(uint8_t* out) {
    uint8_t* px = canvas.read();
    if (px == nullptr) return false;
    memcpy(out, px, size_t(ft::kW) * ft::kH * 4);
    free(px);
    return glGetError() == GL_NO_ERROR;
  }
};

uint64_t fnv(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325u;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3u;
  return h;
}

// The cells (the last draw into each) whose centre pixel is not that draw's colour.
uint32_t wrong_cells(const uint8_t* px, const Draw* draws, uint32_t n) {
  uint32_t wrong = 0;
  for (uint32_t i = 0; i < n; ++i) {
    bool last = true;
    for (uint32_t j = i + 1; j < n; ++j) last &= draws[j].cell != draws[i].cell;
    if (!last) continue;
    const uint32_t x = 8 + 12 * (draws[i].cell % 20), y = 8 + 12 * (draws[i].cell / 20);
    uint32_t got;
    memcpy(&got, px + 4 * (y * ft::kW + x), 4);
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
  d[n++] = {false, a ^ (1u << 22), 60};
  return n;
}

// Case 3: the real pair thread with `delay_ms` before each link. Returns the blocks drawn.
uint32_t threaded(uint32_t delay_ms, const char* dir) {
  static uint64_t on_hash[40000];
  static uint8_t px[ft::kW * ft::kH * 4];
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
    ft::Canvas canvas;
    CHECK(canvas.open());
    Runner on(canvas, true);
    Draw d[16];
    const double t0 = now_ms();
    // Until the thread has saved every pair queued, then three blocks more (each key hit again).
    while (blocks < 40000 && extra < 3 && now_ms() - t0 < 120000) {
      canvas.clear();
      const uint32_t n = block(blocks, d);
      CHECK(on.seq(d, n));
      CHECK(on.pixels(px));
      on_hash[blocks++] = fnv(px, sizeof px);
      if (on.fc.pending() != 0) ++pending_mid;
      const pairlink::Counts c = pairlink::counts();
      if (c.queued == 4 && c.linked + c.failed == 4) ++extra;
      else usleep(500);  // the thread runs at a low priority: leave it the core on a loaded host
    }
    fshader::set_pair_queue(nullptr);
    pairlink::stop();
    const pairlink::Counts c = pairlink::counts();
    printf("thread (delay %u ms): %u blocks, %u with a pair pending; %u queued, %u linked off the "
           "render thread, %u failed, %u dropped; %u loaded late, %u pending at the end, %u linked "
           "by a draw\n",
           delay_ms, blocks, pending_mid, c.queued, c.linked, c.failed, c.dropped,
           on.fc.linked_late(), on.fc.pending(), g_draw_links);
    CHECK(extra == 3 && c.queued == 4 && c.linked == 4 && c.failed == 0 && c.dropped == 0);
    CHECK(g_draw_links == 0 && on.fc.linked_late() == 4 && on.fc.pending() == 0);
    CHECK(pending_mid > 0);  // at least one block drew a pair pending
  }
  fshader::set_link_log(nullptr);
  fshader::set_binary_dir(nullptr);
  {
    ft::Canvas canvas;
    CHECK(canvas.open());
    Runner off(canvas, false);
    Draw d[16];
    for (uint32_t k = 0; k < blocks; ++k) {
      canvas.clear();
      const uint32_t n = block(k, d);
      CHECK(off.seq(d, n));
      CHECK(off.pixels(px));
      if (fnv(px, sizeof px) != on_hash[k]) {
        printf("block %u: the linked picture differs from the separable one\n", k);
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
  static uint8_t on_px[ft::kW * ft::kH * 4], off_px[ft::kW * ft::kH * 4];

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
      ft::Canvas canvas;
      CHECK(canvas.open());
      canvas.clear();
      Runner on(canvas, true);
      CHECK(on.seq(draws, 4));
      CHECK(on.pixels(on_px));
      late = on.fc.linked_late(), pending = on.fc.pending();
    }
    fshader::set_pair_queue(nullptr);
    fshader::set_binary_dir(nullptr);
    {
      ft::Canvas canvas;
      CHECK(canvas.open());
      canvas.clear();
      Runner off(canvas, false);
      CHECK(off.seq(draws, 4));
      CHECK(off.pixels(off_px));
    }
    printf("saved in the queue call: %u saved, %u loaded late, %u pending; %s\n", g_sync_saved,
           late, pending, memcmp(on_px, off_px, sizeof on_px) == 0 ? "same picture" : "DIFFERENT");
    CHECK(g_sync_saved == 2 && late == 2 && pending == 0);
    CHECK(memcmp(on_px, off_px, sizeof on_px) == 0 && wrong_cells(on_px, draws, 4) == 0);
    remove_dir(dir);
  }

  // 2. A's repeats pending (A and its variant queued), A's variant saved, A's repeats again (a
  // pending draw with a linked variant), A saved, one A (A's entry linked, its pipeline retired),
  // then B's repeats, a new pending pair: its entry keeps its own separable pipeline and is not
  // given A's variant.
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
      ft::Canvas canvas;
      CHECK(canvas.open());
      canvas.clear();
      Runner on(canvas, true);
      CHECK(on.seq(p1, 6));
      saved &= save_q(1);  // A's instanced pair (queued second)
      CHECK(on.seq(p2, 6));
      saved &= save_q(0);  // A's pair
      CHECK(on.seq(&p3, 1));
      CHECK(on.seq(p4, 6));
      CHECK(on.pixels(on_px));
      calls_on = on.instanced_calls;
    }
    fshader::set_pair_queue(nullptr);
    fshader::set_binary_dir(nullptr);
    uint64_t calls_off = 0;
    {
      ft::Canvas canvas;
      CHECK(canvas.open());
      canvas.clear();
      Runner off(canvas, false);
      CHECK(off.seq(p1, 6));
      CHECK(off.seq(p2, 6));
      CHECK(off.seq(&p3, 1));
      CHECK(off.seq(p4, 6));
      CHECK(off.pixels(off_px));
      calls_off = off.instanced_calls;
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

  // 3. The real thread, at once and with 3 ms and 20 ms before each link.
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
      ft::Canvas canvas;
      CHECK(canvas.open());
      canvas.clear();
      Runner on(canvas, true);
      const Draw a = {false, 0xFF00FF00u, 0};
      CHECK(on.seq(&a, 1));
      const double t0 = now_ms();
      while (pairlink::counts().linked == 0 && now_ms() - t0 < 20000) usleep(10000);
      CHECK(pairlink::counts().linked == 1);
      Draw more[6];
      for (uint32_t i = 0; i < 3; ++i) more[i] = {false, 0xFFFF0000u, 20 + i};
      for (uint32_t i = 3; i < 6; ++i) more[i] = {true, 0xFF00FFC0u, 40 + i};
      CHECK(on.seq(more, 6));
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

  // 5. Case 3's binaries all corrupt (two truncated after their header, two a whole header over
  // bytes no driver takes), the thread running: the separable picture, no draw links.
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
      ft::Canvas canvas;
      CHECK(canvas.open());
      Runner on(canvas, true);
      for (uint32_t k = 0; k < 40; ++k) {
        canvas.clear();
        const uint32_t m = block(k, d);
        CHECK(on.seq(d, m));
        CHECK(on.pixels(on_px));
        hashes[k] = fnv(on_px, sizeof on_px);
        if (k == 20) usleep(100000);  // the thread has had its turn at every pair
      }
      total = on.fc.pending();
    }
    fshader::set_pair_queue(nullptr);
    pairlink::stop();
    fshader::set_link_log(nullptr);
    fshader::set_binary_dir(nullptr);
    const pairlink::Counts c = pairlink::counts();
    uint32_t differ = 0;
    {
      ft::Canvas canvas;
      CHECK(canvas.open());
      Runner off(canvas, false);
      for (uint32_t k = 0; k < 40; ++k) {
        canvas.clear();
        const uint32_t m = block(k, d);
        CHECK(off.seq(d, m));
        CHECK(off.pixels(off_px));
        differ += fnv(off_px, sizeof off_px) != hashes[k];
      }
    }
    printf("corrupt binaries: %u queued, %u linked off the render thread, %u failed; %u pending "
           "at the end, %u linked by a draw, %u of 40 blocks differ\n",
           c.queued, c.linked, c.failed, total, g_draw_links, differ);
    CHECK(c.queued == 4 && g_draw_links == 0 && differ == 0);
    remove_dir(dir3);
  }

  // 6. Two program caches asking for one pair while the thread waits out its delay: the pair is
  // queued once, linked once.
  {
    char dir[] = "/tmp/g_pairlink.XXXXXX";
    make_dir(dir);
    fshader::set_binary_dir(dir);
    char why6[128] = "";
    CHECK(pairlink::start(eglGetCurrentDisplay(), 200, why6, sizeof why6));
    g_nkeys = 0;
    fshader::set_pair_queue(forward);
    {
      ft::Canvas canvas;
      CHECK(canvas.open());
      canvas.clear();
      const Draw a = {false, 0xFF00FF00u, 0};
      Runner first(canvas, true);
      CHECK(first.seq(&a, 1));
      Runner second(canvas, true);
      CHECK(second.seq(&a, 1));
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
  return pass("pairlink");
}
