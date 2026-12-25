// The linked programs (runtime/pica/replay/fshader.h Program::linked): each draw's vertex and
// fragment shader linked into one program, drawn with glUseProgram, and the same draws with two
// separable stage programs in a pipeline object. Each case draws the same sequence both ways,
// and the two colour buffers must be equal pixel for pixel and hold the colours the draws give:
// - two programs of one vertex shader drawn in turn, each pair of draws with the same c20 (so a
//   record of the sent uniforms shared by the two programs would skip the second's c) and
//   different constant colours: every quad where its own c20 puts it, in its own colour;
// - a run of repeats (an instanced variant, a linked program of its own) with one constant
//   colour, a draw of the other program, and a run of the same program's repeats with another
//   constant: the variant, made once for the first run, draws each run with that run's colour;
// - with a binary directory, a second set of caches loads every linked program from its binary
//   (nothing linked from source) and draws the same picture;
// - with a pair queue as well (fshader.h set_pair_queue), no pair is linked by a draw: each is
//   queued once and drawn with its separable pipeline until its binary is saved
//   (fshader::prelink_pair, here between two draws as a pair thread would), then with its linked
//   program - the program and its instanced variant each pending or linked, in every mix - and
//   the picture is the one the separable path draws.
#include <GLES3/gl32.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "combiner.h"
#include "egl.h"
#include "fshader.h"
#include "fshader_test.h"
#include "vsh_test.h"
#include "vshader.h"

using namespace vt;

namespace {

// Vertex program ADD o0, c20, v0; MOV o1, v1; END, with the outputs of one quad moved by c20;
// stages 1-5 pass the previous stage's colour on.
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

// Stage 0: program A the constant colour (Replace), program B the constant times the vertex
// colour (Modulate): two fragment sources of one vertex shader.
void program(pica::Gpu& g, bool b, uint32_t constant) {
  const uint32_t s = pica::texenv_reg(0);
  put(g, s, 0x000E000Eu);  // source 1 the constant, source 2 the vertex colour (0)
  put(g, s + 2, b ? 0x00010001u : 0);  // Modulate, else Replace
  put(g, s + 3, constant);
}

struct Draw {
  bool b;             // program B, else A
  uint32_t constant;  // its stage 0 constant (RGBA8, R in the low byte)
  uint32_t cell;      // c20 puts the quad into cell `cell` (20 a row)
};

uint32_t colour_of(const Draw& d) { return d.b ? d.constant & 0xFF0000FFu : d.constant; }

// One set of caches and its draw sequence on a canvas, in linked or separable mode. A run of
// consecutive draws that differ only in c20 is drawn as one instanced call through the variant
// of the vertex shader; the base program is looked up first, as a draw of the run would.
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
    if (fshader::binary_dir_set()) {
      // No loop in this program. A new configuration with identical GLSL
      // must reuse the shader (and therefore the already loaded linked pair).
      ++v.ints[0][0];
      uint32_t alias = 0, used = 0;
      CHECK(vc.get(g, v, &alias, &used) == pica::kNumRegs);
      CHECK(alias == base_shader && used == inputs && vc.size() == 2);
      CHECK(vc.get(g, v, &alias, &used) == pica::kNumRegs && alias == base_shader);
      --v.ints[0][0];
    }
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
    return fc.get(*c, *v, shader, nullptr, p, 1, pica::kCountNone, &vc, linked) == pica::kNumRegs;
  }

  bool run(const Draw* draws, uint32_t n, uint8_t** px,
           void (*before)(uint32_t, const Runner&) = nullptr) {
    canvas.clear();
    bool ok = true;
    for (uint32_t i = 0; i < n && ok;) {
      if (before != nullptr) before(i, *this);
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
    *px = canvas.read();
    return ok && glGetError() == GL_NO_ERROR;
  }
};

// The pixels where the two buffers differ, and the cells (the last draw into each) whose centre
// pixel is not that draw's colour.
void judge(const uint8_t* on, const uint8_t* off, const Draw* draws, uint32_t n, uint32_t* diff,
           uint32_t* wrong) {
  *diff = *wrong = 0;
  for (uint32_t i = 0; i < ft::kW * ft::kH; ++i)
    *diff += memcmp(on + 4 * i, off + 4 * i, 4) != 0;
  for (uint32_t i = 0; i < n; ++i) {
    bool last = true;
    for (uint32_t j = i + 1; j < n; ++j) last &= draws[j].cell != draws[i].cell;
    if (!last) continue;
    const uint32_t x = 8 + 12 * (draws[i].cell % 20), y = 8 + 12 * (draws[i].cell / 20);
    uint32_t got;
    memcpy(&got, on + 4 * (y * ft::kW + x), 4);
    if (got != colour_of(draws[i])) {
      if (*wrong < 3) printf("cell %u: %08x, want %08x\n", draws[i].cell, got, colour_of(draws[i]));
      ++*wrong;
    }
  }
}

uint32_t g_links = 0;
// What set_pair_log was told in one run: how many pairs of the vertex program itself and of its
// instanced variant, and a sum over their hashes that does not depend on the order.
struct Told {
  uint32_t plain, instanced;
  uint64_t sum;
};
Told g_told = {};

// Case 4's pair queue: what Cache::get queued, in order; save(q) saves the q-th.
struct Queued {
  uint64_t key;
  char *vertex, *fragment;
};
Queued g_queued[8];
uint32_t g_nqueued = 0, g_queue_calls = 0;
void record(uint64_t key, const char* vertex, const char* fragment) {
  ++g_queue_calls;
  if (g_nqueued < 8) g_queued[g_nqueued++] = {key, strdup(vertex), strdup(fragment)};
}
bool g_prelink_failed = false;
void save(uint32_t q) {
  if (q >= g_nqueued || fshader::prelink_pair(g_queued[q].key, g_queued[q].vertex,
                                              g_queued[q].fragment) != fshader::Prelinked::kLinked)
    g_prelink_failed = true;
}
// Before draw 11 A's instanced pair is saved (queued second: A, A's variant, B), before draw 22
// A's and B's: A's variant from draw 11 belongs to a pending base program, from draw 22 both are
// linked; B's repeats from draw 32 use a linked base program whose variant is queued then.
uint32_t g_late_22 = 0;
void between(uint32_t i, const Runner& r) {
  if (i == 11) save(1);
  if (i == 22) g_late_22 = r.fc.linked_late(), save(0), save(2);
}

}  // namespace

uint32_t g_preloaded_loads = 0;

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  CHECK(vshader::instance_slots() >= 2);

  // 1. A and B in turn, each pair with the same c20 and the pair moved one cell on: B drawn over
  // A, so each cell is B's colour; B's c sent though A's was the same.
  {
    ft::Canvas canvas;
    CHECK(canvas.open());
    Draw draws[40];
    for (uint32_t i = 0; i < 40; ++i)
      draws[i] = {(i & 1) != 0, (i & 1) != 0 ? 0xFF00FF80u : 0xFF00FF00u, i / 2};
    uint8_t *on = nullptr, *off = nullptr;
    bool ok_on, ok_off;
    {
      Runner r(canvas, true);
      ok_on = r.run(draws, 40, &on);
    }
    {
      Runner r(canvas, false);
      ok_off = r.run(draws, 40, &off);
    }
    uint32_t diff, wrong;
    judge(on, off, draws, 40, &diff, &wrong);
    printf("in turn: %u pixels differ, %u cells wrong\n", diff, wrong);
    CHECK(ok_on && ok_off && diff == 0 && wrong == 0);
    free(on);
    free(off);
  }

  // 2. Repeats of A in green (one instanced call), one draw of B, repeats of A in blue: the
  // variant of A's program draws each run in its own colour; then one more A in green alone.
  {
    ft::Canvas canvas;
    CHECK(canvas.open());
    Draw draws[23];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 10; ++i) draws[n++] = {false, 0xFF00FF00u, i};
    draws[n++] = {true, 0xFF0040C0u, 20};
    for (uint32_t i = 0; i < 10; ++i) draws[n++] = {false, 0xFFFF0000u, 40 + i};
    draws[n++] = {false, 0xFF00FF00u, 60};
    draws[n++] = {true, 0xFF0040C0u, 61};
    uint8_t *on = nullptr, *off = nullptr;
    uint64_t calls_on = 0, calls_off = 0;
    bool ok_on, ok_off;
    {
      Runner r(canvas, true);
      ok_on = r.run(draws, n, &on);
      calls_on = r.instanced_calls;
    }
    {
      Runner r(canvas, false);
      ok_off = r.run(draws, n, &off);
      calls_off = r.instanced_calls;
    }
    uint32_t diff, wrong;
    judge(on, off, draws, n, &diff, &wrong);
    printf("variant: %llu instanced calls, %u pixels differ, %u cells wrong\n",
           (unsigned long long)calls_on, diff, wrong);
    CHECK(ok_on && ok_off && calls_on == 2 && calls_off == 2 && diff == 0 && wrong == 0);

    // 3. The same with a binary directory: the first caches link their programs from source and
    // save them, the second loads them all and draws the same picture.
    char dir[] = "/tmp/g_linked.XXXXXX";
    CHECK(mkdtemp(dir) != nullptr);
    fshader::set_binary_dir(dir);
    fshader::set_link_log([](const char* stage, uint64_t, uint64_t, double) {
      if (strcmp(stage, "linked") == 0) ++g_links;
    });
    fshader::set_pair_log([](uint64_t vertex, uint32_t instances, uint64_t fragment) {
      (instances == 0 ? g_told.plain : g_told.instanced) += 1;
      g_told.sum += vertex * 3 + fragment;
    });
    uint8_t *first = nullptr, *second = nullptr;
    g_links = 0;
    bool ok_first, ok_second;
    {
      Runner r(canvas, true);
      ok_first = r.run(draws, n, &first);
      const uint32_t links_first = g_links;
      const Told told_first = g_told;
      g_links = 0, g_told = {};
      {
        Runner r2(canvas, true);
        ok_second = r2.run(draws, n, &second);
        const uint32_t links_second = g_links;
        const Told told_second = g_told;
        uint32_t diff2, wrong2;
        judge(second, on, draws, n, &diff2, &wrong2);
        printf("binaries: %u linked from source, then %u; %u pixels differ\n", links_first,
               links_second, diff2);
        // A, B and A's instanced variant.
        CHECK(ok_first && ok_second && links_first == 3 && links_second == 0 && diff2 == 0 &&
              wrong2 == 0);
        // The pair log tells the same three whether they are linked or loaded, the variant apart.
        CHECK(told_first.plain == 2 && told_first.instanced == 1 && told_second.plain == 2 &&
              told_second.instanced == 1 && told_first.sum == told_second.sum);

        // 3b. Preloaded (fshader.h preload): the saved pairs' keys (their file names) and one with
        // no file are preloaded, then the files are deleted: a third cache links nothing, each of
        // its three pairs is a preloaded program (logged so, no file read), and the picture is the
        // same; nothing is left to drop. Preloaded once before and not drawn, all three are
        // dropped.
        uint64_t keys[8];
        uint32_t nkeys = 0;
        if (DIR* d = opendir(dir)) {
          while (const dirent* x = readdir(d))
            if (x->d_name[0] != '.' && nkeys < 7) keys[nkeys++] = strtoull(x->d_name, nullptr, 16);
          closedir(d);
        }
        keys[nkeys] = 0x5A5A5A5A5A5A5A5Au;  // no file: skipped
        const uint32_t held_unused = fshader::preload(keys, nkeys + 1);
        const uint32_t dropped = fshader::preload_drop();
        // 3c. The held list's lifetimes (fshader.h preload): a key given twice is held once; a
        // second preload deletes what the first held; prelink_pair's load check (no stage) neither
        // takes nor deletes it; preload_drop deletes every held program, so the context's live
        // program names are as before.
        auto live = [] {
          uint32_t count = 0;
          for (GLuint name = 1; name < 4096; ++name)
            count += glIsProgram(name) == GL_TRUE ? 1u : 0u;
          return count;
        };
        const uint32_t live_before = live();
        uint64_t twice[9];
        for (uint32_t k = 0; k <= nkeys; ++k) twice[k] = keys[k];
        twice[nkeys + 1] = keys[0];
        const uint32_t held_twice = fshader::preload(twice, nkeys + 2);
        const uint32_t held_again = fshader::preload(keys, nkeys + 1);
        const fshader::Prelinked checked = fshader::prelink_pair(keys[0], "", "");
        const uint32_t dropped_again = fshader::preload_drop();
        // A room asked before each pair's load ends the preload at its first false; the pairs
        // after it are not loaded (fshader.h preload).
        static uint32_t s_asks;
        s_asks = 0;
        const uint32_t held_room = fshader::preload(keys, nkeys + 1, [] { return ++s_asks <= 2; });
        const uint32_t asks_room = s_asks;
        const uint32_t dropped_room = fshader::preload_drop();
        printf("room: %u held of %u keys, room asked %u times, %u dropped\n", held_room,
               nkeys + 1, asks_room, dropped_room);
        CHECK(held_room == 2 && asks_room == 3 && dropped_room == 2);
        const uint32_t live_after = live();
        printf("held lifetimes: %u held with a key twice, %u again, %u dropped; %u live programs "
               "before, %u after\n",
               held_twice, held_again, dropped_again, live_before, live_after);
        CHECK(held_twice == 3 && held_again == 3 && checked == fshader::Prelinked::kCached &&
              dropped_again == 3 && live_after == live_before);
        const uint32_t held = fshader::preload(keys, nkeys + 1);
        for (uint32_t k = 0; k < nkeys; ++k) {
          char path[64];
          snprintf(path, sizeof path, "%s/%016llx.bin", dir, (unsigned long long)keys[k]);
          CHECK(unlink(path) == 0);
        }
        fshader::set_load_log([](const char* stage, uint64_t, double ms, bool ok) {
          if (strcmp(stage, "linked, preloaded") == 0 && ok && ms == 0.0) ++g_preloaded_loads;
        });
        uint8_t* third = nullptr;
        g_links = 0;
        bool ok_third;
        {
          Runner r3(canvas, true);
          ok_third = r3.run(draws, n, &third);
        }
        uint32_t diff3, wrong3;
        judge(third, on, draws, n, &diff3, &wrong3);
        const uint32_t left = fshader::preload_drop();
        printf("preloaded: %u of %u keys held, %u taken by draws, %u linked from source, %u "
               "left; %u pixels differ\n",
               held, nkeys + 1, g_preloaded_loads, g_links, left, diff3);
        CHECK(held_unused == 3 && dropped == 3);
        CHECK(nkeys == 3 && held == 3 && ok_third && g_preloaded_loads == 3 && g_links == 0 &&
              left == 0 && diff3 == 0 && wrong3 == 0);
        fshader::set_load_log(nullptr);
      }
    }
    fshader::set_link_log(nullptr);
    fshader::set_pair_log(nullptr);
    fshader::set_binary_dir(nullptr);
    char cmd[64];
    snprintf(cmd, sizeof cmd, "rm -r %s", dir);
    CHECK(system(cmd) == 0);
    free(first);
    free(second);
    free(on);
    free(off);
  }

  // 4. A pair queue: draws 0-10 all pending, 11-21 A's base program pending and its variant
  // linked, 22-31 A's both linked, then B's repeats: B linked, its variant queued (pending), and
  // B alone after them.
  {
    ft::Canvas canvas;
    CHECK(canvas.open());
    Draw draws[48];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 10; ++i) draws[n++] = {false, 0xFF00FF00u, i};
    draws[n++] = {true, 0xFF0040C0u, 20};
    for (uint32_t i = 0; i < 10; ++i) draws[n++] = {false, 0xFFFF0000u, 40 + i};
    draws[n++] = {true, 0xFF00FF80u, 61};
    for (uint32_t i = 0; i < 10; ++i) draws[n++] = {false, 0xFF0000FFu, 80 + i};
    for (uint32_t i = 0; i < 10; ++i) draws[n++] = {true, 0xFF00FFC0u, 100 + i};
    // B again after its pending variant's pipeline: B's linked program is put in use again.
    draws[n++] = {true, 0xFF00FF40u, 120};
    draws[n++] = {false, 0xFF00FF00u, 121};
    char dir[] = "/tmp/g_linked.XXXXXX";
    CHECK(mkdtemp(dir) != nullptr);
    fshader::set_binary_dir(dir);
    fshader::set_pair_queue(record);
    fshader::set_link_log([](const char* stage, uint64_t, uint64_t, double) {
      if (strcmp(stage, "linked") == 0) ++g_links;
    });
    g_links = 0;
    uint8_t* on = nullptr;
    uint64_t calls_on = 0;
    uint32_t late = 0, pending = 0;
    bool ok_on;
    {
      Runner r(canvas, true);
      ok_on = r.run(draws, n, &on, between);
      calls_on = r.instanced_calls;
      late = r.fc.linked_late();
      pending = r.fc.pending();
    }
    fshader::set_link_log(nullptr);
    fshader::set_pair_queue(nullptr);
    fshader::set_binary_dir(nullptr);
    uint8_t* off = nullptr;
    uint64_t calls_off = 0;
    bool ok_off;
    {
      Runner r(canvas, false);
      ok_off = r.run(draws, n, &off);
      calls_off = r.instanced_calls;
    }
    uint32_t diff, wrong;
    judge(on, off, draws, n, &diff, &wrong);
    printf("queued: %u pairs (%u calls), %u linked by a draw, %u loaded once saved, %u pending at "
           "the end (%u before draw 22); %llu and %llu instanced calls; %u pixels differ, %u "
           "cells wrong\n",
           g_nqueued, g_queue_calls, g_links, late, pending, g_late_22,
           (unsigned long long)calls_on, (unsigned long long)calls_off, diff, wrong);
    // Queued: A, A's variant, B, B's variant; loaded once saved: A's variant, A, B; B's variant
    // (one cache entry) still pending.
    CHECK(ok_on && ok_off && !g_prelink_failed && g_nqueued == 4 && g_queue_calls == 4 &&
          g_links == 0 && late == 3 && pending == 1 && g_late_22 == 1 && calls_on == calls_off &&
          diff == 0 && wrong == 0);
    char cmd[64];
    snprintf(cmd, sizeof cmd, "rm -r %s", dir);
    CHECK(system(cmd) == 0);
    for (uint32_t q = 0; q < g_nqueued; ++q) free(g_queued[q].vertex), free(g_queued[q].fragment);
    free(on);
    free(off);
  }

  CHECK(glGetError() == GL_NO_ERROR);
  return pass("linked");
}
