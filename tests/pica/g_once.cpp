// Draw two buffers of equal content once (runtime/pica/replay/once.h, #262) in the replay: each
// synthetic recording of two eyes (once_test.h) is replayed with the switch on and off, at 1x and
// with the screens at twice their size, and the sessions' saved states - VRAM and the linear heap
// after everything GL held reached them, and which screens are shown - are byte for byte equal.
#include <stdio.h>
#include <string.h>

#include <GLES3/gl32.h>

#include <vector>

#include "egl.h"
#include "once_run.h"
#include "once_test.h"
#include "pipeline.h"
#include "profile.h"
#include "replay.h"
#include "targets.h"

namespace {

using namespace ot;

using Frames = std::vector<std::vector<uint8_t>>;

uint64_t read_backs;  // in the last run()'s frames
char read_back_line[1024];
size_t screen_bytes;  // of the last run()'s top screen
// How run() reads the top screen, when the frames loaded one, before it saves the state.
enum class Screen { kBytes, kTexture } screen_as = Screen::kBytes;

// The top screen's picture, from memory or from the texture a surface presents.
std::vector<uint8_t> top_screen(Session* s) {
  uint32_t rows = 0, w = 0, h = 0;
  if (!session_screen_loaded(s, 0)) return {};
  if (screen_as == Screen::kBytes) {
    const uint8_t* p = session_screen(s, 0, &rows);
    CHECK(p != nullptr);
    return std::vector<uint8_t>(p, p + size_t(rows) * 240 * 3);
  }
  const GLuint texture = session_screen_texture(s, 0, &rows, &w, &h);
  CHECK(texture != 0);
  GLint before = 0;
  GLuint fbo = 0;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &before);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  std::vector<uint8_t> out(size_t(w) * h * 4);
  glReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, out.data());
  CHECK(glGetError() == GL_NO_ERROR);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(before));
  glDeleteFramebuffers(1, &fbo);
  return out;
}

// What a run does besides replaying the frames.
struct How {
  bool ahead = false;       // plans made on their own thread, each record given two early
  bool polled = false;      // with ahead: the two later records given by session_poll's calls
  uint32_t drawn = ~0u;     // this frame drawn completely: the switch set for it alone
  uint32_t reload = ~0u;    // before this frame the state is saved, and a new session loads it
  uint32_t left_out = ~0u;  // the first draw from this frame on is left out (the test hook)
};

Session* prepared(Session* s, const How& how) {
  CHECK(s != nullptr);
  if (how.ahead) session_plan_thread(s);
  if (how.left_out != ~0u) {
    session_leave_out_draws(s);
    session_force_draw_stop(s, how.left_out);
  }
  return s;
}

uint64_t polls;  // session_poll's calls in the last run()

// session_poll's caller: the two records after frame `k`, given from inside its replay.
struct Polled {
  Session* s;
  const Frames* frames;
  const How* how;
  uint32_t k;
  static void call(void* ctx) {
    Polled& p = *static_cast<Polled*>(ctx);
    ++polls;
    for (uint32_t j = p.k + 1; j < p.k + 3 && j < p.frames->size(); ++j)
      if (p.how->reload == ~0u || j < p.how->reload || p.k >= p.how->reload)
        session_plan_ahead(p.s, (*p.frames)[j].data(), uint32_t((*p.frames)[j].size()), j);
  }
};

std::vector<uint8_t> run(const Frames& frames, bool on, once::Counts* counts, const How& how = {}) {
  pipeline::levers = on ? 0 : pipeline::kLeverBothEyes;
  Session* s = prepared(session_open(), how);
  once::Counts before;  // of the sessions closed
  profile::reset();
  profile::on = true;
  polls = 0;
  for (uint32_t k = 0; k < frames.size(); ++k) {
    if (k == how.reload) {
      CHECK(session_save(s, "g_once.reload"));
      before = session_once_counts(s);
      session_close(s);
      uint32_t first = 0;
      s = session_open_state("g_once.reload", &first);
      CHECK(s != nullptr && first == k);
      remove("g_once.reload");
      prepared(s, how);
    }
    if (on) pipeline::levers = k == how.drawn ? pipeline::kLeverBothEyes : 0;
    Polled polled = {s, &frames, &how, k};
    session_poll(s, how.polled ? &Polled::call : nullptr, &polled);
    for (uint32_t j = k; how.ahead && j < (how.polled ? k + 1 : k + 3) && j < frames.size(); ++j)
      if (how.reload == ~0u || j < how.reload || k >= how.reload)
        session_plan_ahead(s, frames[j].data(), uint32_t(frames[j].size()), j);
    const int rc = session_frame(s, frames[k].data(), uint32_t(frames[k].size()), k, nullptr);
    if (rc != 0) printf("frame %u: %s\n", k, session_line(s));
    CHECK(rc == 0);
  }
  profile::on = false;
  read_backs = profile::tally(profile::kReadBacks);
  profile::format_tally(read_back_line, sizeof read_back_line, profile::kReadBacks);
  *counts = session_once_counts(s);
  counts->frames += before.frames, counts->skipped += before.skipped;
  counts->differ += before.differ, counts->refused += before.refused;
  const std::vector<uint8_t> screen = top_screen(s);
  screen_bytes = screen.size();
  char path[] = "g_once.state";
  if (!session_save(s, path)) printf("%s\n", session_line(s));
  FILE* f = fopen(path, "rb");
  CHECK(f != nullptr);
  CHECK(fseek(f, 0, SEEK_END) == 0);
  std::vector<uint8_t> state(size_t(ftell(f)));
  rewind(f);
  CHECK(fread(state.data(), 1, state.size(), f) == state.size());
  fclose(f);
  remove(path);
  session_close(s);
  // Without the processor's state (after 8 bytes of magic, 8 of head and 8 of its own head):
  // draw-once never touches it, and its padding is not set.
  const size_t gpu_end = 24 + pica::Gpu::state_bytes();
  CHECK(state.size() > gpu_end);
  state.erase(state.begin() + 24, state.begin() + gpu_end);
  state.insert(state.end(), screen.begin(), screen.end());
  return state;
}

// The switch on and off give the same; returns what was done with it on.
once::Counts same(const Frames& frames, const char* name) {
  once::Counts counts, none;
  for (int twice = 0; twice < 2; ++twice) {
    targets::native_screens = targets::twice_screens = twice == 1;
    once::Counts on;
    How how;
    how.ahead = twice == 1;
    const std::vector<uint8_t> a = run(frames, true, &on, how);
    CHECK(on.differ == 0);  // planned from the records as from the replay's own state
    const uint64_t with = read_backs;
    char on_line[sizeof read_back_line];
    memcpy(on_line, read_back_line, sizeof on_line);
    const std::vector<uint8_t> b = run(frames, false, &none);
    // Leaving draws out takes no read-back that drawing them would not.
    if (with > read_backs)
      printf("%s (%dx): %s; drawn: %s\n", name, twice + 1, on_line, read_back_line);
    CHECK(with <= read_backs);
    if (a != b) printf("%s (%dx): the states differ\n", name, twice + 1);
    CHECK(a == b);
    CHECK(none.skipped == 0 && none.frames == 0);
    if (how.ahead) {
      // The later records given while a frame is replayed (session_poll): the same again.
      How polled = how;
      polled.polled = true;
      once::Counts by_poll;
      CHECK(run(frames, true, &by_poll, polled) == b);
      CHECK(polls > frames.size());  // at records and at draws
      CHECK(by_poll.differ == 0 && by_poll.skipped == on.skipped && by_poll.restores == on.restores);
    }
    CHECK(twice == 0 || (on.skipped == counts.skipped && on.restores == counts.restores));
    counts = on;
  }
  targets::native_screens = targets::twice_screens = false;
  printf("%s: %llu of %llu draws left out, %llu restores, %llu swaps, %llu in memory, %llu "
         "redirects, %llu left owed\n",
         name, (unsigned long long)counts.skipped, (unsigned long long)counts.draws,
         (unsigned long long)counts.restores, (unsigned long long)counts.swaps,
         (unsigned long long)counts.by_memory, (unsigned long long)counts.redirects,
         (unsigned long long)counts.owed);
  return counts;
}

void plain(Eyes& e) {
  e.both(0, 10, 10);
  e.both(1, 30, 40);
  e.both(2, 20, 20);  // overlaps both: the depth test decides
}

void shown(Eyes& e) {
  e.transfer(kColour[0], kOut[0]);
  e.transfer(kColour[1], kOut[1]);
}

// The game's picture in small: both eyes drawn, copied, each copy sampled by both, a draw into
// the right eye with the left one's depth buffer bound, transferred, the left colour filled after.
std::vector<uint8_t> picture(uint32_t k) {
  Eyes e;
  e.vertices();
  e.clear();
  plain(e);
  e.copy(kColour[0], kTex[0]);
  e.copy(kColour[1], kTex[1]);
  e.draw(0, 50, 50, kTex[1]);
  e.draw(1, 50, 50, kTex[0]);
  e.depth_from = 0;  // both without a depth test, the right one with the left depth bound
  e.draw(1, 80, 80);
  e.draw(0, 80, 80);
  e.depth_from = -1;
  shown(e);
  e.fill(kColour[0], 0);
  return e.record(k);
}

// The switch on and off give the same when something happens in the middle of the run, with
// the plans made ahead.
once::Counts same_when(const Frames& frames, How how, const char* name) {
  how.ahead = true;
  once::Counts on, none;
  const std::vector<uint8_t> a = run(frames, true, &on, how);
  const std::vector<uint8_t> b = run(frames, false, &none, how);
  if (a != b) printf("%s: the states differ\n", name);
  CHECK(a == b);
  CHECK(on.differ == 0);
  printf("%s: %llu frames planned, %llu draws left out\n", name, (unsigned long long)on.frames,
         (unsigned long long)on.skipped);
  return on;
}

// A frame that draws both eyes on what the one before left, without a fill.
std::vector<uint8_t> more(uint32_t k, int x) {
  Eyes e;
  e.vertices();
  e.both(0, x, 100);
  e.copy(kColour[1], kTex[1]);
  shown(e);
  return e.record(k);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  once::plan_check = true;

  {
    const once::Counts c = same({picture(0), picture(1), picture(2)}, "identical eyes");
    CHECK(c.skipped == 15 && c.redirects > 0 && c.by_memory == 0);
  }
  for (int what = 0; what < 3; ++what) {  // one uniform, one vertex byte, one texture
    Eyes e;
    e.vertices();
    e.clear();
    if (what == 0) {
      e.both(0, 10, 10);
      e.draw(0, 30, 40);
      e.draw(1, 31, 40);
    } else if (what == 1) {
      e.draw(0, 10, 10);
      e.end_list();
      e.vertices(1);
      e.draw(1, 10, 10);
    } else {
      e.fill(kTex[0], 0xFF0000FF);
      e.fill(kTex[1], 0xFF00FF00);
      e.both(0, 10, 10, kTex[0], kTex[1]);
    }
    shown(e);
    const once::Counts c = same({e.record(0)}, what == 0 ? "a uniform"
                                               : what == 1 ? "a vertex byte" : "a texture");
    CHECK(c.skipped == 0);
  }
  for (int shade = 0; shade < 2; ++shade) {  // each eye's vertices in a place of its own
    Eyes e;
    e.vertices();
    e.vertices(uint8_t(shade * 200), 0x400);
    e.clear();
    e.draw(0, 10, 10);
    e.vertex_offset = 0x400;
    e.draw(1, 10, 10);
    shown(e);
    const once::Counts c = same({e.record(0)}, shade == 0 ? "two places" : "two places, two shades");
    CHECK(c.skipped == (shade == 0 ? 1u : 0u));
  }
  {  // the start content differs
    Eyes e;
    e.vertices();
    e.clear(0x202020FF, 0x402020FF);
    plain(e);
    shown(e);
    CHECK(same({e.record(0)}, "the start").skipped == 0);
  }
  {  // the second buffer read in the middle
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.draw(0, 60, 60, kColour[1]);
    e.draw(1, 60, 60, kColour[0]);
    e.both(1, 70, 30);
    shown(e);
    const once::Counts c = same({e.record(0)}, "read in the middle");
    CHECK(c.skipped == 3 && c.restores + c.swaps > 0);
  }
  {  // a copy taken from the first buffer, which then moves on; the second is shown later
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.copy(kColour[1], kTex[1]);
    e.draw(0, 60, 60);
    e.draw(0, 90, 30, kTex[1]);
    shown(e);
    const once::Counts c = same({e.record(0)}, "the first moves on");
    CHECK(c.skipped == 3 && c.redirects == 1);
  }
  {  // the eyes part and are equal again
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.copy(kColour[1], kTex[1]);
    e.draw(0, 30, 40);
    e.draw(1, 90, 40);
    shown(e);
    e.clear();
    plain(e);
    shown(e);
    const once::Counts c = same({e.record(0)}, "part and meet");
    CHECK(c.skipped == 6);
  }
  {  // the first eye's depth buffer bound beside the second eye's colour, then at another height
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.depth_from = 0;
    e.draw(1, 80, 80);
    e.draw(0, 80, 80);
    e.depth_from = -1;
    shown(e);  // copies of the colour stay, the colour is filled, and only the depth is owed
    e.fill(kColour[0], 0);
    e.height = 240;  // as the game's bottom screen: no depth test, no depth write
    e.depth_from = 0;
    e.draw(0, 20, 20);
    e.depth_from = -1;
    e.height = 0;
    CHECK(same({e.record(0)}, "another height").skipped == 4);
  }
  {  // the second buffer kept into the next frame, which draws on it without a fill: it is owed,
     // known equal there, and only given its bytes when the session's state is saved
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    const std::vector<uint8_t> first = e.record(0);
    Eyes n;
    n.vertices();
    n.both(0, 100, 100);
    n.copy(kColour[1], kTex[1]);
    shown(n);
    const once::Counts c = same({first, n.record(1)}, "kept");
    CHECK(c.skipped == 4 && c.owed == 4);
  }
  {  // kept, then read after the first buffer was filled: restored before the fill
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    const std::vector<uint8_t> first = e.record(0);
    Eyes n;
    n.fill(kColour[0], 0x11223344);
    n.fill(kDepth[0], 0x00FFFFFF);
    shown(n);
    const once::Counts c = same({first, n.record(1)}, "kept, the first filled");
    CHECK(c.restores + c.swaps == 2);
  }
  {  // kept and filled in the next frame: nothing is ever copied
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    shown(e);
    const std::vector<uint8_t> first = e.record(0);
    Eyes n;
    n.clear();
    const std::vector<uint8_t> second = n.record(1);
    const once::Counts c = same({first, second, picture(2)}, "kept, filled");
    CHECK(c.restores == 0);
  }
  {  // owed, then a frame the planner refuses (the second buffer bound at another height) reads
     // it: restored before that frame
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    const std::vector<uint8_t> first = e.record(0);
    Eyes n;
    n.transfer(kColour[1], kOut[1]);
    n.height = 240;
    n.draw(1, 100, 100);
    const once::Counts c = same({first, n.record(1)}, "kept, then refused");
    CHECK(c.refused == 1 && c.skipped == 3);
  }
  for (Screen as : {Screen::kBytes, Screen::kTexture}) {  // owed, then shown as a screen
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    e.screen = virt(kColour[1]);
    screen_as = as;
    const once::Counts c =
        same({e.record(0)}, as == Screen::kBytes ? "kept, a screen" : "kept, a screen's texture");
    CHECK(screen_bytes != 0 && c.skipped == 3 && c.owed == 2);
  }
  screen_as = Screen::kBytes;
  {  // what may happen between frames whose plans are already made
    Eyes e;
    e.vertices();
    e.clear();
    plain(e);
    shown(e);
    const Frames frames = {e.record(0), more(1, 100), more(2, 130), more(3, 160), picture(4),
                           picture(5)};
    const uint64_t all = same_when(frames, {}, "planned ahead").skipped;
    How how;
    how.drawn = 2;
    CHECK(same_when(frames, how, "a frame drawn completely").skipped < all);
    how = How();
    how.reload = 2;
    CHECK(same_when(frames, how, "a state loaded").skipped != 0);
    how = How();
    how.left_out = 1;
    CHECK(same_when(frames, how, "a draw left out").skipped != 0);
    Eyes n;  // the planner gives up on it: the second buffer bound at another height
    n.height = 240;
    n.draw(1, 100, 100);
    Frames refused = frames;
    refused[2] = n.record(2);
    CHECK(same_when(refused, {}, "a frame given up").refused == 1);
  }
  return pass("once");
}
