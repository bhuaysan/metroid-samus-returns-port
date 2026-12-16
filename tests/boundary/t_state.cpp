// Host test of the boundary's savestate words (layout version 8; boundary.h "Savestates"), both
// sides in two processes:
//  - first_frame: a file created for a loaded state's frame 40 refuses a guest that starts at 0
//    and takes one that starts at 40; its frames are published and read from 40 on, the ring's
//    back-pressure counted from there (three ahead, then the guest waits for the app).
//  - the renderer ask: the guest (a child) asks after publishing frame 41 and waits; the app's
//    next() for frame 42 returns kAsk (not a timeout, not a frame) once it has read 40 and 41; it
//    reads the frame and directory, answers, and the child's ask_renderer returns kWritten (a
//    second ask answered not written returns kNotWritten); then frame 42 comes.
//  - the app's request: request_state writes the directory before the word; the guest's
//    load_state_request reads the word and a NUL-terminated directory; a directory that does not
//    fit is refused, nothing written; answer_state keeps the request's count.
//  - the stop request ends an open ask (kStop) instead of a wait for ever.
// t_state <scratch dir>. Prints "PASS state" last, or "FAIL state: ..." and exits 1.
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "boundary.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL state: %s\n", what);
  ++failures;
}

const uint8_t* frame_record(uint32_t k, uint32_t* size) {
  static uint32_t r[8];
  r[0] = 0x4D415246u;  // "FRAM", frame k, 32 bytes, no records (docs/pica-capture.md)
  r[1] = k;
  r[2] = 32;
  r[3] = 0;
  *size = 32;
  return reinterpret_cast<const uint8_t*>(r);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: t_state <scratch dir>\n");
    return 2;
  }
  char path[1024];
  snprintf(path, sizeof path, "%s/t_state.bin", argv[1]);
  unlink(path);
  const char* why = "";
  boundary::Map app;
  check(boundary::create(path, 2000, &app, &why, false, boundary::kAudioHighWater, 40), "create at frame 40 failed");
  if (failures != 0) return 1;
  boundary::Control& c = *app.control;
  check(c.first_frame == 40 && boundary::load(c.frame_seq) == 40 && boundary::load(c.frame_done) == 40,
        "create did not start the frames at 40");
  boundary::Map g0;
  check(!boundary::attach(path, &g0, &why, 0), "a guest starting at frame 0 was taken");
  if (g0.base != nullptr) munmap(g0.base, boundary::kFileBytes), close(g0.fd);

  // The app's request, in this process (one writer per word: the app's and the guest's words).
  char big[boundary::kStatePathBytes + 1];
  memset(big, 'a', sizeof big - 1);
  big[sizeof big - 1] = '\0';
  check(!boundary::request_state(c, boundary::kStateSave, big) && c.app_state == 0,
        "a directory that does not fit was written");
  check(boundary::request_state(c, boundary::kStateLoad, "/data/st/one"), "a request failed");
  char dir[boundary::kStatePathBytes];
  const uint32_t word = boundary::load_state_request(c, dir);
  check((word & 0xFF) == boundary::kStateLoad && (word >> 8) == 1 && strcmp(dir, "/data/st/one") == 0,
        "the guest did not read the request as written");

  const pid_t child = fork();
  if (child == 0) {
    boundary::Map g;
    if (!boundary::attach(path, &g, &why, 40)) _exit(10);
    boundary::answer_state(g, word, boundary::kStateRefused);
    uint32_t size;
    for (uint32_t k = 40; k < 42; ++k) {
      const uint8_t* r = frame_record(k, &size);
      if (boundary::publish(g, k, r, size) != boundary::Publish::kOk) _exit(11);
    }
    if (boundary::ask_renderer(g, 42, "/data/st/two.tmp") != boundary::Ask::kWritten) _exit(12);
    if (boundary::ask_renderer(g, 42, "/data/st/two.tmp") != boundary::Ask::kNotWritten) _exit(13);
    const uint8_t* r = frame_record(42, &size);
    if (boundary::publish(g, 42, r, size) != boundary::Publish::kOk) _exit(14);
    // An ask nobody answers, ended by the stop request.
    if (boundary::ask_renderer(g, 43, "/data/st/three.tmp") != boundary::Ask::kStop) _exit(15);
    boundary::set_state(g, boundary::kStopped, 0);
    _exit(0);
  }
  uint32_t k = 40, asks = 0, last_count = 0;
  bool bad = false;
  for (int steps = 0; steps < 1000000 && k <= 43; ++steps) {
    const uint8_t* record;
    uint32_t size;
    const boundary::Next r = boundary::next(app, k, &record, &size, &bad, &why);
    if (r == boundary::Next::kTimeout) continue;
    if (r == boundary::Next::kFrame) {
      boundary::done(app, k);
      ++k;
      continue;
    }
    if (r == boundary::Next::kAsk) {
      uint32_t frame = 0;
      const uint32_t count = boundary::renderer_asked(c, &frame, dir);
      // Each ask once (an ask stays open until it is answered; after the stop request next()
      // no longer returns it).
      if (count == last_count) continue;
      last_count = count;
      ++asks;
      if (asks <= 2) {
        check(frame == k && frame == 42 && strcmp(dir, "/data/st/two.tmp") == 0,
              "the ask came before the frames before it were read, or names another frame or directory");
        boundary::renderer_answer(app, count, asks == 1);
      } else {
        check(frame == 43 && k == 43, "the third ask names another frame");
        boundary::request_stop(app);
      }
      continue;
    }
    break;  // kStopped
  }
  int status = 0;
  waitpid(child, &status, 0);
  check(!bad, why);
  check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the guest's side failed (its exit code names the step)");
  if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) printf("guest side exit %d\n", WEXITSTATUS(status));
  check(asks == 3 && k == 43, "the app did not see the three asks and the frames 40-42");
  check((boundary::load(c.guest_state) >> 8) == 1 && (boundary::load(c.guest_state) & 0xFF) == boundary::kStateRefused,
        "the answer does not name the request's count and result");
  munmap(app.base, boundary::kFileBytes);
  close(app.fd);
  unlink(path);

  // Once the app asked the guest to stop, next() no longer returns an open ask (the stop ends it
  // on the guest's side): it waits for the end as for any frame, here
  // its timeout. Without the stop it returns kAsk. (Next::kAsk returned after the stop as well
  // left the test above passing: its loop skips an ask it has seen.) The guest's word is written
  // by this process, standing in for the guest.
  boundary::Map a2;
  check(boundary::create(path, 50, &a2, &why), "create for the stop case failed");
  if (failures != 0) return 1;
  boundary::Control& c2 = *a2.control;
  boundary::store(c2.renderer_ask, 1u << 8 | 1);
  const uint8_t* rec2;
  uint32_t size2;
  bool bad2 = false;
  check(boundary::next(a2, 0, &rec2, &size2, &bad2, &why) == boundary::Next::kAsk,
        "an open ask was not returned before the stop");
  boundary::request_stop(a2);
  check(boundary::next(a2, 0, &rec2, &size2, &bad2, &why) == boundary::Next::kTimeout && !bad2,
        "an open ask was returned after the app's stop request");
  munmap(a2.base, boundary::kFileBytes);
  close(a2.fd);
  unlink(path);
  if (failures != 0) return 1;
  printf("PASS state\n");
  return 0;
}
