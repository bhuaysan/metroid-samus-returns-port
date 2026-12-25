// The boundary's protocol (runtime/shared/boundary.h), with both sides in two host processes on
// one file, as the guest and the app run it. Each part is checked:
//   frames     2000 frames cross, the app waiting for the guest in the first half and the guest
//              for the app (a full ring) in the second; each frame's payload is made from its
//              own number and checked against the number the app expects next, so a lost,
//              repeated or stale frame fails, not only a bad checksum; any wait that ended by its
//              timeout fails (a lost wake-up ends in a timeout; a wake sent before the publish
//              does not: the frame then arrives with the next signal, one frame late);
//   stop       the app's stop request wakes a guest that waits on a full ring, at once;
//   state      the guest's end (run_state) wakes an app that waits for a frame, at once;
//   gone       the app dies while the guest waits: the guest's wait times out and it sees the
//              app gone (its lock released) — the guest's defined behaviour, then it ends;
//   refuse     a file of another layout is refused at attach;
//   parts      frames of one part and of several (a slot's size, 4 bytes more, 2.5 slots, more
//              parts than the ring has slots) cross between two processes byte for byte, the app
//              slow so the guest waits between parts; the counters end where the parts say;
// "frames" and "parts" also look ahead (peek): a frame seen is byte for byte the one published,
// and next() returns it at the same place.
// "frames" and "parts" run twice: the guest publishing a finished record (publish()), and building
// it in pieces as the capture does (Record: in its slot when that is free).
//   in slot    a record built in the next slot is read there, and neither next() nor peek() sees
//              it before it is published; its publish time is the publish's, not the start's;
//   full ring  with no slot free the record is built in the buffer, without a wait, and waits at
//              its publish as before;
//   overflow   a record that outgrows its slot moves to the buffer and goes in three parts;
//   stop built a stop while a record is built in a slot: nothing is published.
//   torn       a slot whose part number is not the next one is refused by name;
//   cut        the app's stop while the guest waits between two parts ends the publish: the app
//              gets no frame, and frame_seq does not count it.
// In "frames" every frame's publish time (published_ns) is the guest's, after the app's start and
// no later than the app's receive, in order. "waited" checks that a frame's publish time is taken
// after publish()'s wait for a free slot; "refuse" also refuses a file of layout version 6.
// Every wait here uses 2000 ms, so a lost wake-up is a counted timeout, not a slow pass.
#include "boundary.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {

using namespace boundary;

char g_path[4096];
int g_fail = 0;

#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);               \
      g_fail = 1;                                                      \
    }                                                                  \
  } while (0)

uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000 + uint64_t(t.tv_nsec) / 1000;
}

void sleep_us(uint32_t us) {
  struct timespec t = {time_t(us / 1000000), long(us % 1000000) * 1000};
  nanosleep(&t, nullptr);
}

// Frame k's record: the docs/pica-capture.md header ("FRAM", k, size, 0 records) and then bytes
// that only k makes; its size varies with k, from 16 bytes to just under 64 KiB.
uint32_t make_frame(uint32_t k, uint8_t* out) {
  const uint32_t size = 16 + (k * 2654435761u >> 16) % 0xFFF0 / 4 * 4;
  const uint32_t head[4] = {0x4D415246u, k, size, 0};
  memcpy(out, head, 16);
  uint32_t x = k * 0x9E3779B9u + 1;
  for (uint32_t i = 16; i < size; ++i) {
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    out[i] = uint8_t(x);
  }
  return size;
}

// Frame k's record `from` published: whole by publish(), or (`built`) put in three pieces into a
// Record, which builds it in its slot when that is free. `pause_us` between the first two pieces.
Publish send(Map& m, Record& r, bool built, uint32_t k, const uint8_t* from, uint32_t size,
             uint32_t pause_us = 0) {
  if (!built) return publish(m, k, from, size);
  record_begin(m, r);
  const uint32_t a = size < 16 ? size : 16, b = a + (size - a) / 2;
  if (record_put(r, from, a) != nullptr) _exit(9);
  if (pause_us != 0) sleep_us(pause_us);
  if (record_put(r, from + a, b - a) != nullptr || record_put(r, from + b, size - b) != nullptr)
    _exit(9);
  return record_publish(m, k, r);
}

// The guest's side of "frames": publish frames 0..n-1, slowly in the first half, then end.
[[noreturn]] void guest_frames(uint32_t n, bool built) {
  Map m;
  const char* why;
  if (!attach(g_path, &m, &why)) {
    printf("FAIL guest attach: %s\n", why);
    _exit(1);
  }
  set_state(m, kRunning, 0);
  static uint8_t frame[0x10000];
  Record r;
  for (uint32_t k = 0; k < n; ++k) {
    // The app waits for each of the first half, `built` with the record half made in its slot.
    const uint32_t pause = k < n / 2 ? 200 : 0;
    if (!built && pause != 0) sleep_us(pause);
    const uint32_t size = make_frame(k, frame);
    if (send(m, r, built, k, frame, size, built ? pause : 0) != Publish::kOk) {
      printf("FAIL guest publish %u\n", k);
      _exit(1);
    }
  }
  set_state(m, kStopped, 4);
  _exit(0);
}

void frames(bool built) {
  constexpr uint32_t kFrames = 2000;
  Map m;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  const uint64_t t_start = now_us() * 1000;
  const pid_t guest = fork();
  if (guest == 0) guest_frames(kFrames, built);
  static uint8_t want[0x10000];
  uint32_t k = 0, bad_payload = 0, bad_time = 0, peeked = 0, bad_peek = 0;
  const uint8_t* seen[kFrameSlots] = {};  // by frame number: where peek() saw it
  uint64_t last_pub = t_start;
  bool bad = false;
  for (;;) {
    const uint8_t* record;
    uint32_t size;
    const Next r = next(m, k, &record, &size, &bad, &why);
    if (r == Next::kTimeout) continue;  // counted in app_timeouts, checked below
    if (r == Next::kStopped) {
      if (bad) request_stop(m);  // the guest ends instead of waiting on a ring nobody reads
      break;
    }
    const uint64_t pub = published_ns(m, k), got = now_us() * 1000 + 1000;  // now_us() truncates
    if (pub < last_pub || pub < t_start || pub > got) ++bad_time;
    last_pub = pub;
    const uint32_t n = make_frame(k, want);
    if (size != n || memcmp(record, want, n) != 0) ++bad_payload;
    if (seen[k % kFrameSlots] != nullptr && seen[k % kFrameSlots] != record) ++bad_peek;
    seen[k % kFrameSlots] = nullptr;
    if (k >= kFrames / 2) sleep_us(200);  // the guest fills the ring and waits for these
    for (uint32_t d = 1; d <= kFrameSlots; ++d) {
      const uint8_t* ahead = nullptr;
      uint32_t bytes = 0;
      if (!peek(m, d, k + d, &ahead, &bytes)) break;
      if (d == kFrameSlots) ++bad_peek;  // more than the ring holds beside this one
      const uint32_t next_size = make_frame(k + d, want);
      if (bytes != next_size || memcmp(ahead, want, next_size) != 0) ++bad_peek;
      seen[(k + d) % kFrameSlots] = ahead;
      ++peeked;
    }
    done(m, k);
    ++k;
  }
  int status = 0;
  waitpid(guest, &status, 0);
  const Control& c = *m.control;
  printf("frames: %u read, %u bad payloads, %u bad publish times, timeouts guest %u app %u, exit "
         "%d\n", k, bad_payload, bad_time, c.guest_timeouts, c.app_timeouts, c.exit_code);
  CHECK(bad_time == 0);
  CHECK(peeked > kFrames / 2 && bad_peek == 0);
  if (bad) printf("FAIL frames: %s\n", why);
  CHECK(!bad && k == kFrames && bad_payload == 0);
  CHECK(c.guest_timeouts == 0 && c.app_timeouts == 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  CHECK(c.run_state == kStopped && c.exit_code == 4 && c.frame_seq == kFrames);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// "stop": the guest fills the ring (3 frames, the app reads none) and waits in publish; 50 ms
// later the app asks it to stop. publish must return kStop long before the 2000 ms timeout.
void stop() {
  Map m;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  const pid_t guest = fork();
  if (guest == 0) {
    Map g;
    if (!attach(g_path, &g, &why)) _exit(1);
    static uint8_t frame[0x10000];
    for (uint32_t k = 0; k < 3; ++k)
      if (publish(g, k, frame, make_frame(k, frame)) != Publish::kOk) _exit(2);
    const uint64_t t0 = now_us();
    const Publish r = publish(g, 3, frame, make_frame(3, frame));
    const uint64_t waited = now_us() - t0;
    printf("stop: the waiting guest returned after %llu us\n", (unsigned long long)waited);
    _exit(r == Publish::kStop && waited < 1000000 ? 0 : 3);
  }
  while (load(m.control->frame_seq) < 3) sleep_us(1000);
  sleep_us(50000);  // the guest is asleep in its wait by now
  request_stop(m);
  int status = 0;
  waitpid(guest, &status, 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  CHECK(m.control->guest_timeouts == 0);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// "waited": the guest fills the ring (3 frames, the app reads none) and
// waits in publish for frame 3; 50 ms later the app frees frame 0's slot. Frame 3's publish time
// is after that (publish_ns is taken after the wait for a free slot), frame 2's before it.
void waited() {
  Map m;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  const pid_t guest = fork();
  if (guest == 0) {
    Map g;
    if (!attach(g_path, &g, &why)) _exit(1);
    static uint8_t frame[0x10000];
    for (uint32_t k = 0; k < 4; ++k)
      if (publish(g, k, frame, make_frame(k, frame)) != Publish::kOk) _exit(2);
    set_state(g, kStopped, 4);
    _exit(0);
  }
  while (load(m.control->frame_seq) < 3) sleep_us(1000);
  sleep_us(50000);  // the guest is asleep in its wait for frame 3's slot by now
  uint64_t pub[4] = {};
  uint64_t freed = 0;
  bool bad = false;
  for (uint32_t k = 0; k < 4; ++k) {
    const uint8_t* record;
    uint32_t size;
    Next r;
    do r = next(m, k, &record, &size, &bad, &why);
    while (r == Next::kTimeout);
    CHECK(r == Next::kFrame);
    if (r != Next::kFrame) break;
    pub[k] = published_ns(m, k);
    if (k == 0) freed = now_us() * 1000;  // truncated down: before done() frees the slot
    done(m, k);
  }
  int status = 0;
  waitpid(guest, &status, 0);
  printf("waited: frame 2 published %lld us before the slot was freed, frame 3 %lld us after\n",
         (long long)(freed - pub[2]) / 1000, (long long)(pub[3] - freed) / 1000);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  CHECK(pub[2] != 0 && pub[2] < freed && pub[3] >= freed);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// "state": the app waits for frame 0; the guest publishes none, and 50 ms in it ends. next()
// must return kStopped at once, with no timeout.
void state() {
  Map m;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  const pid_t guest = fork();
  if (guest == 0) {
    Map g;
    if (!attach(g_path, &g, &why)) _exit(1);
    set_state(g, kRunning, 0);
    sleep_us(50000);
    set_state(g, kStopped, 3);
    _exit(0);
  }
  const uint8_t* record;
  uint32_t size;
  bool bad;
  const uint64_t t0 = now_us();
  Next r;
  do r = next(m, 0, &record, &size, &bad, &why);
  while (r == Next::kTimeout);
  const uint64_t waited = now_us() - t0;
  printf("state: the waiting app returned after %llu us\n", (unsigned long long)waited);
  int status = 0;
  waitpid(guest, &status, 0);
  CHECK(r == Next::kStopped && !bad && waited < 1000000);
  CHECK(m.control->app_timeouts == 0 && m.control->exit_code == 3);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// "gone": the app (a child here) creates the file, reads two frames and dies without a word.
// The guest fills the ring, waits, times out (200 ms), finds the app's lock released and gets
// kGone, within a few timeouts.
void gone() {
  int ready[2];
  CHECK(pipe(ready) == 0);
  const pid_t app = fork();
  if (app == 0) {
    Map m;
    const char* why;
    if (!create(g_path, 200, &m, &why)) _exit(1);
    if (write(ready[1], "r", 1) != 1) _exit(1);
    for (uint32_t k = 0; k < 2; ++k) {
      const uint8_t* record;
      uint32_t size;
      bool bad;
      Next r;
      do r = next(m, k, &record, &size, &bad, &why);
      while (r == Next::kTimeout);
      if (r != Next::kFrame) _exit(1);
      done(m, k);
    }
    _exit(0);  // dies holding its lock: the kernel releases it
  }
  char c;
  CHECK(read(ready[0], &c, 1) == 1);
  Map g;
  const char* why;
  CHECK(attach(g_path, &g, &why));
  static uint8_t frame[0x10000];
  Publish r = Publish::kOk;
  uint32_t k = 0;
  const uint64_t t0 = now_us();
  for (; k < 100 && (r = publish(g, k, frame, make_frame(k, frame))) == Publish::kOk; ++k) {
  }
  const uint64_t waited = now_us() - t0;
  int status = 0;
  waitpid(app, &status, 0);
  printf("gone: the guest saw the app gone at frame %u after %llu us, %u timeouts\n", k,
         (unsigned long long)waited, g.control->guest_timeouts);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  CHECK(r == Publish::kGone && k == 5 && g.control->guest_timeouts >= 1 && waited < 2000000);
  munmap(g.base, kFileBytes);
  close(g.fd);
  close(ready[0]);
  close(ready[1]);
}

// "refuse": attach refuses another magic and another slot size; publish refuses a record that
// does not fit a slot, and publishes nothing.
void refuse() {
  Map m, g;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  store(m.control->magic, kMagic + 1);
  CHECK(!attach(g_path, &g, &why) && strcmp(why, "the boundary file's identity or sizes are "
                                                "not this build's") == 0);
  store(m.control->magic, kMagic);
  // A file of layout version 6 (no publish_ns) is refused by name.
  m.control->layout_version = 6;
  Map v6;
  CHECK(!attach(g_path, &v6, &why) && strcmp(why, "the boundary file's identity or sizes are "
                                                  "not this build's") == 0);
  m.control->layout_version = kLayoutVersion;
  m.control->frame_slot_bytes = kFrameSlotBytes / 2;
  Map h;
  CHECK(!attach(g_path, &h, &why));
  m.control->frame_slot_bytes = kFrameSlotBytes;
  Map ok;
  CHECK(attach(g_path, &ok, &why));
  static uint8_t big[kPartBytes];   // a slot's most: one part
  CHECK(publish(ok, 0, big, kPartBytes) == Publish::kOk);
  CHECK(m.control->frame_seq == 1 && m.control->part_seq == 1);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// Frame k of `size` bytes for "parts": the record header, then bytes only k and their place make.
void make_big(uint32_t k, uint32_t size, uint8_t* out) {
  const uint32_t head[4] = {0x4D415246u, k, size, 0};
  memcpy(out, head, 16);
  uint32_t x = k * 0x9E3779B9u + 7;
  for (uint32_t i = 16; i < size; ++i) {
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    out[i] = uint8_t(x);
  }
}

constexpr uint32_t kBigSizes[] = {16, kPartBytes, kPartBytes + 4, kPartBytes * 2 + kPartBytes / 2,
                                  40, kPartBytes * 4 + 8, 16};
constexpr uint32_t kBigFrames = sizeof kBigSizes / sizeof kBigSizes[0];

[[noreturn]] void guest_parts(bool built) {
  Map m;
  const char* why;
  if (!attach(g_path, &m, &why)) {
    printf("FAIL parts guest attach: %s\n", why);
    _exit(1);
  }
  set_state(m, kRunning, 0);
  uint8_t* frame = static_cast<uint8_t*>(malloc(kPartBytes * 4 + 8));
  Record r;
  for (uint32_t k = 0; k < kBigFrames; ++k) {
    make_big(k, kBigSizes[k], frame);
    if (send(m, r, built, k, frame, kBigSizes[k]) != Publish::kOk) {
      printf("FAIL parts guest publish %u\n", k);
      _exit(1);
    }
  }
  set_state(m, kStopped, 4);
  _exit(0);
}

void parts(bool built) {
  Map m;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  const pid_t guest = fork();
  if (guest == 0) guest_parts(built);
  uint8_t* want = static_cast<uint8_t*>(malloc(kPartBytes * 4 + 8));
  uint32_t k = 0, bad_payload = 0, bad_time = 0, all_parts = 0;
  uint64_t last_pub = 0;
  bool bad = false;
  for (;;) {
    const uint8_t* record;
    uint32_t size;
    const Next r = next(m, k, &record, &size, &bad, &why);
    if (r == Next::kTimeout) continue;  // counted in app_timeouts, checked below
    if (r == Next::kStopped) {
      if (bad) request_stop(m);
      break;
    }
    if (k >= kBigFrames) { ++bad_payload; break; }
    make_big(k, kBigSizes[k], want);
    if (size != kBigSizes[k] || memcmp(record, want, size) != 0) ++bad_payload;
    for (uint32_t d = 1; d < kFrameSlots && k + d < kBigFrames; ++d) {
      const uint8_t* ahead = nullptr;
      uint32_t bytes = 0;
      if (!peek(m, d, k + d, &ahead, &bytes)) break;
      make_big(k + d, kBigSizes[k + d], want);
      if (bytes != kBigSizes[k + d] || bytes > kPartBytes || memcmp(ahead, want, bytes) != 0)
        ++bad_payload;
    }
    make_big(k, kBigSizes[k], want);
    // One part is read in its slot; a frame in parts is the app's own copy.
    const bool in_ring = record >= m.base && record < m.base + kFileBytes;
    if (in_ring != (size <= kPartBytes)) ++bad_payload;
    const uint64_t pub = published_ns(m, k);
    if (pub < last_pub) ++bad_time;
    last_pub = pub;
    all_parts += (size - 1) / kPartBytes + 1;
    sleep_us(20000);  // the guest fills the ring and waits for this app between parts
    done(m, k);
    ++k;
  }
  int status = 0;
  waitpid(guest, &status, 0);
  const Control& c = *m.control;
  printf("parts: %u frames read, %u parts, %u bad payloads, %u bad publish times, timeouts "
         "guest %u app %u\n", k, all_parts, bad_payload, bad_time, c.guest_timeouts, c.app_timeouts);
  if (bad) printf("FAIL parts: %s\n", why);
  CHECK(!bad && k == kBigFrames && bad_payload == 0 && bad_time == 0 && all_parts == 14);
  CHECK(c.part_seq == all_parts && c.part_done == all_parts && c.frame_seq == kBigFrames &&
        c.frame_done == kBigFrames);
  CHECK(c.guest_timeouts == 0 && c.app_timeouts == 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0 && c.exit_code == 4);
  free(want);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// Takes the next published frame k and checks it is make_big's of `size` bytes; returns where.
const uint8_t* take(Map& m, uint32_t k, uint32_t size) {
  const uint8_t* record = nullptr;
  uint32_t got = 0;
  bool bad = false;
  const char* why = "";
  const Next r = next(m, k, &record, &got, &bad, &why);
  CHECK(r == Next::kFrame && !bad);
  if (r != Next::kFrame) return nullptr;
  uint8_t* want = static_cast<uint8_t*>(malloc(size));
  make_big(k, size, want);
  CHECK(got == size && memcmp(record, want, size) == 0);
  free(want);
  return record;
}

// Both sides in this process, for the steps in between: a ring of its own for each case.
void both(Map& app, Map& guest) {
  const char* why;
  CHECK(create(g_path, 20, &app, &why));
  CHECK(attach(g_path, &guest, &why));
}

void both_end(Map& app, Map& guest) {
  munmap(guest.base, kFileBytes);
  close(guest.fd);
  munmap(app.base, kFileBytes);
  close(app.fd);
}

// "in slot": the second frame is built in slot 1 while the app holds frame 0: nothing shows it,
// neither next() (the app waits and times out) nor peek(), until it is published.
void in_slot() {
  Map m, g;
  both(m, g);
  Record r;
  constexpr uint32_t kSize = 4096;
  static uint8_t frame[kSize];
  make_big(0, kSize, frame);
  CHECK(send(g, r, true, 0, frame, kSize) == Publish::kOk);
  CHECK(take(m, 0, kSize) == slot(m, 0) + kSlotHeaderBytes);
  make_big(1, kSize, frame);
  record_begin(g, r);
  CHECK(r.in_slot && r.data == slot(g, 1) + kSlotHeaderBytes && r.room == kPartBytes);
  CHECK(record_put(r, frame, kSize / 2) == nullptr);
  const uint8_t* ahead = nullptr;
  uint32_t bytes = 0;
  CHECK(!peek(m, 1, 1, &ahead, &bytes));
  CHECK(record_put(r, frame + kSize / 2, kSize / 2) == nullptr);  // whole, and still unseen
  CHECK(!peek(m, 1, 1, &ahead, &bytes) && m.control->part_seq == 1 && m.control->frame_seq == 1);
  done(m, 0);
  const uint8_t* record;
  uint32_t size;
  bool bad = false;
  const char* why;
  CHECK(next(m, 1, &record, &size, &bad, &why) == Next::kTimeout);
  sleep_us(2000);
  const uint64_t before = now_us() * 1000;
  CHECK(record_publish(g, 1, r) == Publish::kOk && !r.in_slot && r.used == 0);
  CHECK(take(m, 1, kSize) == slot(m, 1) + kSlotHeaderBytes);
  CHECK(published_ns(m, 1) >= before);  // of the publish, not of the record's start
  done(m, 1);
  CHECK(m.control->part_seq == 2 && m.control->part_done == 2 && m.control->guest_timeouts == 0);
  both_end(m, g);
}

// "full ring": three frames unread. The fourth is built in the buffer, at once; once the app has
// freed a slot its publish copies it there.
void full_ring() {
  Map m, g;
  both(m, g);
  Record r;
  constexpr uint32_t kSize = 4096;
  static uint8_t frame[kSize];
  for (uint32_t k = 0; k < kFrameSlots; ++k) {
    make_big(k, kSize, frame);
    CHECK(send(g, r, true, k, frame, kSize) == Publish::kOk);
  }
  CHECK(free_slot(g) == nullptr);
  make_big(3, kSize, frame);
  record_begin(g, r);
  CHECK(!r.in_slot && record_put(r, frame, kSize) == nullptr && !r.in_slot && r.data == r.own);
  CHECK(g.control->guest_timeouts == 0);  // neither waited
  CHECK(take(m, 0, kSize) != nullptr);
  done(m, 0);
  // The slot freed during the frame does not move the record; its publish takes it.
  CHECK(!r.in_slot && record_publish(g, 3, r) == Publish::kOk);
  for (uint32_t k = 1; k <= 3; ++k) {
    CHECK(take(m, k, kSize) == slot(m, k) + kSlotHeaderBytes);
    done(m, k);
  }
  CHECK(m.control->frame_seq == 4 && m.control->part_seq == 4 && m.control->guest_timeouts == 0);
  both_end(m, g);
}

// "overflow": a record that fills its slot exactly stays there; one more word moves it to the
// buffer, and it grows to 2.5 parts: three slots, the first written again, joined by the app.
void overflow() {
  Map m, g;
  both(m, g);
  Record r;
  constexpr uint32_t kSize = kPartBytes * 2 + kPartBytes / 2;
  uint8_t* frame = static_cast<uint8_t*>(malloc(kSize));
  make_big(0, kSize, frame);
  record_begin(g, r);
  CHECK(r.in_slot);
  CHECK(record_put(r, frame, 1000) == nullptr);
  CHECK(record_put(r, frame + 1000, kPartBytes - 1000) == nullptr && r.in_slot &&
        r.used == kPartBytes);
  CHECK(record_put(r, frame + kPartBytes, 4) == nullptr && !r.in_slot && r.data == r.own);
  CHECK(record_put(r, frame + kPartBytes + 4, kSize - kPartBytes - 4) == nullptr);
  CHECK(m.control->part_seq == 0);
  CHECK(record_publish(g, 0, r) == Publish::kOk);
  CHECK(m.control->part_seq == 3 && m.control->frame_seq == 1);
  take(m, 0, kSize);
  done(m, 0);
  CHECK(m.control->part_done == 3 && m.control->guest_timeouts == 0);
  // The buffer is kept; the next record is built in a slot again.
  record_begin(g, r);
  CHECK(r.in_slot && r.data == slot(g, 3) + kSlotHeaderBytes);
  free(frame);
  free(r.own);
  both_end(m, g);
}

// "stop built": the app asks the guest to end while a record is built in a slot.
void stop_built() {
  Map m, g;
  both(m, g);
  Record r;
  static uint8_t frame[4096];
  make_big(0, sizeof frame, frame);
  record_begin(g, r);
  CHECK(r.in_slot && record_put(r, frame, 64) == nullptr);
  request_stop(m);
  CHECK(record_put(r, frame + 64, sizeof frame - 64) == nullptr);
  CHECK(record_publish(g, 0, r) == Publish::kStop);
  set_state(g, kStopped, 5);
  const uint8_t* record;
  uint32_t size;
  bool bad = false;
  const char* why;
  CHECK(next(m, 0, &record, &size, &bad, &why) == Next::kStopped && !bad);
  CHECK(m.control->part_seq == 0 && m.control->frame_seq == 0);
  both_end(m, g);
}

// "torn": a frame of two parts whose second slot names part 0 again is refused by name.
void torn() {
  Map m, g;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  CHECK(attach(g_path, &g, &why));
  uint8_t* frame = static_cast<uint8_t*>(malloc(kPartBytes + 64));
  make_big(0, kPartBytes + 64, frame);
  CHECK(publish(g, 0, frame, kPartBytes + 64) == Publish::kOk && m.control->part_seq == 2);
  reinterpret_cast<SlotHeader*>(slot(m, 1))->part = 0;
  const uint8_t* record;
  uint32_t size;
  bool bad = false;
  CHECK(next(m, 0, &record, &size, &bad, &why) == Next::kStopped && bad &&
        strcmp(why, "a slot does not hold the part of the frame its sequence numbers name") == 0);
  free(frame);
  munmap(g.base, kFileBytes);
  close(g.fd);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

// "cut": the guest publishes a frame of five parts; the app reads none, so the guest waits after
// the third. The app's stop ends that wait: publish returns kStop, the guest ends (exit 5), the
// app reads the three parts there are and gets kStopped, not a frame and not a fault.
void cut() {
  Map m;
  const char* why;
  CHECK(create(g_path, 2000, &m, &why));
  const pid_t guest = fork();
  if (guest == 0) {
    Map g;
    if (!attach(g_path, &g, &why)) _exit(1);
    set_state(g, kRunning, 0);
    const uint32_t size = kPartBytes * 4 + 8;
    uint8_t* frame = static_cast<uint8_t*>(malloc(size));
    make_big(0, size, frame);
    const Publish r = publish(g, 0, frame, size);
    set_state(g, kStopped, 5);
    _exit(r == Publish::kStop ? 0 : 1);
  }
  while (load(m.control->part_seq) < kFrameSlots) sleep_us(1000);
  sleep_us(50000);
  request_stop(m);
  const uint8_t* record;
  uint32_t size;
  bool bad = false;
  Next r;
  while ((r = next(m, 0, &record, &size, &bad, &why)) == Next::kTimeout) {
  }
  int status = 0;
  waitpid(guest, &status, 0);
  const Control& c = *m.control;
  printf("cut: next %d, bad %d, parts published %u read %u, frames %u\n", int(r), int(bad),
         c.part_seq, c.part_done, c.frame_seq);
  CHECK(r == Next::kStopped && !bad && c.part_seq == 3 && c.part_done == 3 && c.frame_seq == 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0 && c.exit_code == 5);
  munmap(m.base, kFileBytes);
  close(m.fd);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: t_boundary <scratch-dir>\n");
    return 2;
  }
  snprintf(g_path, sizeof g_path, "%s/boundary.bin", argv[1]);
  setvbuf(stdout, nullptr, _IONBF, 0);
  frames(false);
  frames(true);
  in_slot();
  full_ring();
  overflow();
  stop_built();
  stop();
  waited();
  state();
  gone();
  refuse();
  parts(false);
  parts(true);
  torn();
  cut();
  unlink(g_path);
  if (g_fail != 0) return 1;
  printf("PASS boundary\n");
  return 0;
}
