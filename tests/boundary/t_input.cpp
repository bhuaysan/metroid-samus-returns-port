// The boundary's input block (runtime/shared/boundary.h, "Input").
//   t_input <dir>
//     layout   the block's words are at 0x100-0x10f of the control page, the file size and the
//              frame slots are where layout version 1 had them;
//     tear     a writer process (attach(), as the guest maps the file, but writing as the app
//              does) writes 2,000,000 samples, each made from one counter c, while this process
//              reads; every sample read must be one c's whole sample, and c must never go back.
//              Reads that met the writer mid-write are allowed (they return false) and counted;
//              every 1000 samples the writer waits until the reader has seen that sample, so the
//              reads overlap the writes at least 2000 times whatever the scheduler does;
//     no wait  with input_seq held odd (a writer stopped mid-write), read_input returns false
//              after its bounded tries instead of waiting, and leaves the old sample alone.
//     latch    a press and release written between two guest reads (write_sample, take_input) is
//              in the buttons of the next read and not in the one after; a held button stays; a
//              latch the guest has acknowledged starts again; a failed read acknowledges nothing;
//              a press missed by the acknowledgement race is seen once more, never lost;
//     stick    the app's stick mapping (app/jni/input.h, stick_cpad): the dead zone, the scale,
//              the sign of Y, the clamp by length.
//     event    the app_event word: at 0x180 on a cache line of its own, 0 in a new file; each
//              send_event gives a new word with the kind and the count, the same kind twice two
//              different words; the count wraps within 24 bits and the word is never 0;
//              app_mark at 0x1c0, 0 in a new file, +1 per send_mark.
//     gyro     the three angle words at 0x118-0x123 go with the sample (written through the
//              latch, read by take_input); gyro_delta takes the turn modulo 2^32, across the wrap
//              in both directions, and a sum of the deltas of a long walk over the wrap is the
//              walk's whole turn.
//     gravity  the three gravity words at 0x124-0x12f, on the sample's cache line, go with the
//              sample, signed, every bit (the latch and take_input), and a failed read keeps the
//              gravity of the sample before.
//   t_input live <file> <pad> <touch_xy> <touch_down> [cpad=<x>,<y>] [then=<pad>]
//                [event=home|sleep ...] [later=<k>:home|sleep]
//                [at=<k>:<pad>:<xy>:<down>:<x>,<y>[:<yaw>,<pitch>,<roll>] ...] [mark=<k> ...]
//                [gyro=<yaw>,<pitch>,<roll>] [grav=<x>,<y>,<z>]
//                -- <command...>
//     the app's side for a guest program: creates the boundary file, writes one input sample
//     (with the circle pad <x>, <y>; then, with then=, a second sample with the buttons <pad>,
//     both before the guest starts, through the latch as the app writes them; each event=
//     written into app_event before the guest starts, in order, and later= once frame <k> has
//     been read; each at= a sample written through the latch once frame <k> has been read, at
//     most 16, in rising <k>; each mark= a mark, send_mark, once frame <k> has been read, at
//     most 8, in rising <k>; gyro= the first sample's accumulated angles, and an at= sample's
//     after its circle pad, 0 when not given; each a signed or unsigned 32-bit value, written
//     modulo 2^32; grav= the first sample's gravity, and an at= sample's after its angles as a
//     fourth group :<x>,<y>,<z>, 0 when not given), runs the command (the guest with --boundary
//     <file>), reads and frees every frame it publishes until it ends, and prints
//     "t_input: command exit <n>"; exits 0 when it could do that, 1 otherwise.
#include "boundary.h"

#include "../../app/jni/input.h"

#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

using namespace boundary;

int g_fail = 0;

#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);               \
      g_fail = 1;                                                      \
    }                                                                  \
  } while (0)

// Sample c: the pad's twelve bits are c's low bits, touch_xy the rest of c, touch_down, cpad,
// pressed and the three angles hashes of c. A sample whose words come from two counters fails consistent(); the
// file's first sample, all zero, is counter 0.
Input make(uint32_t c) {
  Input in;
  in.pad = c & kPadMask;
  in.touch_xy = c >> 12;
  in.touch_down = c * 2654435761u ^ 0x5A5A5A5Au;
  in.cpad = c * 40503u ^ 0xA5A5A5A5u;
  in.pressed = c * 2246822519u ^ 0x3C3C3C3Cu;
  in.gyro_yaw = c * 3266489917u ^ 0x0F0F0F0Fu;
  in.gyro_pitch = c * 668265263u ^ 0xF0F0F0F0u;
  in.gyro_roll = c * 374761393u ^ 0x69696969u;
  in.grav_x = int32_t(c * 2246822507u ^ 0x13579BDFu);
  in.grav_y = int32_t(c * 3266489909u ^ 0x2468ACE0u);
  in.grav_z = int32_t(c * 2654435769u ^ 0x7E57C0DEu);
  return in;
}
bool consistent(const Input& in, uint32_t* c) {
  *c = in.pad | in.touch_xy << 12;
  if (in.pad == 0 && in.touch_xy == 0 && in.touch_down == 0 && in.cpad == 0 && in.pressed == 0 &&
      in.gyro_yaw == 0 && in.gyro_pitch == 0 && in.gyro_roll == 0 && in.grav_x == 0 &&
      in.grav_y == 0 && in.grav_z == 0)
    return true;  // before the writer
  const Input want = make(*c);
  return in.pad == want.pad && in.touch_xy == want.touch_xy && in.touch_down == want.touch_down &&
         in.cpad == want.cpad && in.pressed == want.pressed && in.gyro_yaw == want.gyro_yaw &&
         in.gyro_pitch == want.gyro_pitch && in.gyro_roll == want.gyro_roll &&
         in.grav_x == want.grav_x && in.grav_y == want.grav_y && in.grav_z == want.grav_z;
}

// latch: the app's writes and the guest's reads in one process, in a chosen order.
void latch_tests(Control& c) {
  Latch l;
  Reader r;
  Input in;
  auto app = [&](uint32_t pad) {
    in.pad = pad;
    write_sample(c, l, in);
  };
  // A press and release between two reads: seen by the next read, not by the one after.
  app(0x001);
  app(0x000);
  CHECK(take_input(c, r) == 0x001);
  CHECK(take_input(c, r) == 0x000);
  CHECK(load(c.input_ack) == load(c.input_seq));
  // A held button stays while held, and goes at the read after its release.
  app(0x002);
  CHECK(take_input(c, r) == 0x002);
  CHECK(take_input(c, r) == 0x002);
  app(0x000);
  CHECK(take_input(c, r) == 0x000);
  // The latch starts again once the guest has acknowledged: a press of X after the guest read
  // the release of B brings X alone, not B.
  app(0x400);
  app(0x000);
  CHECK(take_input(c, r) == 0x400);
  // Two short presses between two reads: both are seen in the one frame.
  app(0x001);
  app(0x000);
  app(0x800);
  app(0x000);
  CHECK(take_input(c, r) == 0x801);
  CHECK(take_input(c, r) == 0x000);
  // A read that meets a write (input_seq odd) takes and acknowledges nothing: the press written
  // before it is still seen at the next read that succeeds.
  app(0x010);
  app(0x000);
  const uint32_t acked = load(c.input_ack);
  store(c.input_seq, load(c.input_seq) + 1);
  CHECK(take_input(c, r) == 0x000);   // the old sample, already taken
  CHECK(load(c.input_ack) == acked);
  store(c.input_seq, load(c.input_seq) + 1);
  CHECK(take_input(c, r) == 0x010);
  // The race: the guest reads the last sample after the app loaded input_ack and before its
  // next write (forced here by leaving the acknowledgement behind): the press is seen once more,
  // never lost.
  app(0x020);
  app(0x000);
  CHECK(take_input(c, r) == 0x020);
  store(c.input_ack, load(c.input_seq) - 2);   // as if the acknowledgement came late
  app(0x000);   // the app's next event: its latch still holds 0x020
  CHECK(load(c.input_pressed) == 0x020);
  CHECK(take_input(c, r) == 0x020);
  CHECK(take_input(c, r) == 0x000);
  app(0x000);   // acknowledged now: the latch starts again
  CHECK(load(c.input_pressed) == 0x000);
  CHECK(take_input(c, r) == 0x000);
  // The stick goes with the sample, untouched by the latch.
  in.cpad = cpad_word(-156, 156);
  app(0x000);
  CHECK(take_input(c, r) == 0x000 && r.last.cpad == cpad_word(-156, 156));
  in.cpad = 0;
}

// event: the app_event word, written as the app does and read as the guest does.
void event_tests(Control& c) {
  CHECK(offsetof(Control, app_event) == 0x180 && offsetof(Control, app_event) % 64 == 0);
  CHECK(offsetof(Control, input_ack) + 64 <= 0x180 && offsetof(Control, audio_written) == 0x200);
  CHECK(load_event(c) == 0);                          // a new file: no event yet
  send_event(c, kEventHome);
  CHECK(load_event(c) == (1u << 8 | kEventHome));
  const uint32_t first = load_event(c);
  send_event(c, kEventHome);                          // the same kind again: a new word
  CHECK(load_event(c) == (2u << 8 | kEventHome) && load_event(c) != first);
  send_event(c, kEventSleep);
  CHECK(load_event(c) == (3u << 8 | kEventSleep));
  store(c.app_event, 0xFFFFFFu << 8 | kEventSleep);   // the count's last value: it wraps
  send_event(c, kEventHome);
  CHECK(load_event(c) == kEventHome && load_event(c) != 0);
  store(c.app_event, 0);
  // app_mark on a cache line of its own between app_event and the audio ring, 0 in a new file,
  // one more with each mark.
  CHECK(offsetof(Control, app_mark) == 0x1c0 && offsetof(Control, app_mark) % 64 == 0);
  CHECK(load_mark(c) == 0);
  send_mark(c);
  CHECK(load_mark(c) == 1);
  send_mark(c);
  CHECK(load_mark(c) == 2 && load_event(c) == 0);
  store(c.app_mark, 0xFFFFFFFFu);
  send_mark(c);
  CHECK(load_mark(c) == 0);                           // wraps: still a new count
  store(c.app_mark, 0);
}

// gyro: the angles go with the sample, and the guest's difference is modulo 2^32.
void gyro_tests(Control& c) {
  CHECK(offsetof(Control, input_gyro_yaw) == 0x118 && offsetof(Control, input_gyro_pitch) == 0x11c &&
        offsetof(Control, input_gyro_roll) == 0x120);
  CHECK(offsetof(Control, input_gyro_roll) + 4 <= offsetof(Control, input_ack));
  CHECK(offsetof(Control, input_gyro_roll) / 64 == offsetof(Control, input_seq) / 64);  // one line
  CHECK(kGyroUnitsPerDegree == 65536);
  // Through the latch and take_input, as the app writes and the guest reads: every bit.
  Latch l;
  Reader r;
  Input in;
  in.gyro_yaw = 0x80000001u, in.gyro_pitch = 0x7FFFFFFFu, in.gyro_roll = 0xFFFFFFFFu;
  write_sample(c, l, in);
  CHECK(load(c.input_gyro_yaw) == 0x80000001u && load(c.input_gyro_pitch) == 0x7FFFFFFFu &&
        load(c.input_gyro_roll) == 0xFFFFFFFFu);
  take_input(c, r);
  CHECK(r.last.gyro_yaw == 0x80000001u && r.last.gyro_pitch == 0x7FFFFFFFu &&
        r.last.gyro_roll == 0xFFFFFFFFu);
  // A failed read (input_seq odd) keeps the angles of the sample before.
  in.gyro_yaw = 5;
  write_sample(c, l, in);
  store(c.input_seq, load(c.input_seq) + 1);
  take_input(c, r);
  CHECK(r.last.gyro_yaw == 0x80000001u);
  store(c.input_seq, load(c.input_seq) + 1);
  take_input(c, r);
  CHECK(r.last.gyro_yaw == 5);
  // The difference: across the wrap both ways, the largest turn each way.
  CHECK(gyro_delta(5, 0xFFFFFFFBu) == 10 && gyro_delta(0xFFFFFFFBu, 5) == -10);
  CHECK(gyro_delta(0x80000005u, 0x7FFFFFFBu) == 10 && gyro_delta(0x7FFFFFFBu, 0x80000005u) == -10);
  CHECK(gyro_delta(0x7FFFFFFFu, 0) == 0x7FFFFFFF && gyro_delta(0x80000000u, 0) == INT32_MIN);
  CHECK(gyro_delta(90 * kGyroUnitsPerDegree, 0) == 90 * kGyroUnitsPerDegree);
  // A walk of 100,000 steps of odd sizes, about 146 turns of the word: the deltas between the
  // words as written sum to the walk's turn, exactly.
  uint32_t word = 0xFFFF0000u, before = word;
  int64_t walked = 0, summed = 0;
  uint32_t x = 12345;
  for (int i = 0; i < 100000; ++i) {
    x = x * 1103515245u + 12345u;
    const int32_t step = (int32_t(x >> 8) - (1 << 21)) | 1;   // odd, one in eight backwards
    walked += step;
    word += uint32_t(step);
    summed += gyro_delta(word, before);
    before = word;
  }
  CHECK(summed == walked && walked > (int64_t(1) << 32) * 100);
  in = Input{};
  write_sample(c, l, in);
}

// gravity: the three words go with the sample, signed, every bit.
void gravity_tests(Control& c) {
  CHECK(offsetof(Control, input_grav_x) == 0x124 && offsetof(Control, input_grav_y) == 0x128 &&
        offsetof(Control, input_grav_z) == 0x12c);
  CHECK(offsetof(Control, input_grav_z) + 4 <= offsetof(Control, input_ack));
  CHECK(offsetof(Control, input_grav_z) / 64 == offsetof(Control, input_seq) / 64);  // one line
  CHECK(kGravityUnitsPerG == 512 && kGravityMax == 32767);
  Latch l;
  Reader r;
  Input in;
  in.grav_x = -kGravityMax, in.grav_y = kGravityMax, in.grav_z = INT32_MIN;
  write_sample(c, l, in);
  auto word = [](const int32_t& w) { return __atomic_load_n(&w, __ATOMIC_ACQUIRE); };
  CHECK(word(c.input_grav_x) == -kGravityMax && word(c.input_grav_y) == kGravityMax &&
        word(c.input_grav_z) == INT32_MIN);
  take_input(c, r);
  CHECK(r.last.grav_x == -kGravityMax && r.last.grav_y == kGravityMax && r.last.grav_z == INT32_MIN);
  // A failed read (input_seq odd) keeps the gravity of the sample before.
  in.grav_x = 1, in.grav_y = -512, in.grav_z = 7;
  write_sample(c, l, in);
  store(c.input_seq, load(c.input_seq) + 1);
  take_input(c, r);
  CHECK(r.last.grav_x == -kGravityMax && r.last.grav_y == kGravityMax && r.last.grav_z == INT32_MIN);
  store(c.input_seq, load(c.input_seq) + 1);
  take_input(c, r);
  CHECK(r.last.grav_x == 1 && r.last.grav_y == -512 && r.last.grav_z == 7);
  in = Input{};
  write_sample(c, l, in);
}

void stick_tests() {
  CHECK(stick_cpad(0, 0) == 0);
  CHECK(stick_cpad(0.09f, 0) == 0 && stick_cpad(0.07f, -0.07f) == 0);   // inside the dead zone
  CHECK(stick_cpad(0.11f, 0) == cpad_word(17, 0));                       // 0.11 * 156 = 17.16
  CHECK(stick_cpad(1, 0) == cpad_word(156, 0) && stick_cpad(-1, 0) == cpad_word(-156, 0));
  CHECK(stick_cpad(0, -1) == cpad_word(0, 156));                         // Android up is 3DS up
  CHECK(stick_cpad(0, 1) == cpad_word(0, -156));
  CHECK(stick_cpad(1.2f, -1.5f) == cpad_word(97, 122));  // shortened to radius 156, its direction kept
  CHECK(stick_cpad(0.5f, 0.5f) == cpad_word(78, -78));
  CHECK(stick_cpad(__builtin_nanf(""), 0.5f) == 0);
}

int tests(const char* dir) {
  // layout
  CHECK(offsetof(Control, input_seq) == 0x100 && offsetof(Control, input_pad) == 0x104);
  CHECK(offsetof(Control, input_touch_xy) == 0x108 && offsetof(Control, input_touch_down) == 0x10c);
  CHECK(offsetof(Control, input_cpad) == 0x110 && offsetof(Control, input_pressed) == 0x114);
  CHECK(offsetof(Control, input_ack) == 0x140 && offsetof(Control, input_ack) % 64 == 0);
  CHECK(offsetof(Control, input_seq) % 64 == 0 && offsetof(Control, input_seq) >= 0x084 + 60);
  // Layout 4 adds the audio ring after the frame slots: they do not move; layout 5 adds app_event
  // in the control page, so nothing moves either; layout 9 puts the angles into the input block's
  // own padding, layout 10 the gravity there too.
  CHECK(kLayoutVersion == 12 && sizeof(Control) == 0x1000 &&
        kFileBytes == 0x1000 + 3 * (8u << 20) + 0x5000);
  char path[4096];
  snprintf(path, sizeof path, "%s/input.bin", dir);
  Map m;
  const char* why = "";
  if (!create(path, 2000, &m, &why)) {
    printf("FAIL create: %s\n", why);
    return 1;
  }
  CHECK(slot(m, 0) == m.base + 0x1000 && slot(m, 1) == m.base + 0x1000 + (8u << 20));
  Input z;
  CHECK(read_input(*m.control, &z) && z.pad == 0 && z.touch_xy == 0 && z.touch_down == 0 &&
        z.cpad == 0 && z.pressed == 0 && z.gyro_yaw == 0 && z.gyro_pitch == 0 && z.gyro_roll == 0 &&
        z.grav_x == 0 && z.grav_y == 0 && z.grav_z == 0);

  // tear: the child writes, this process reads. Every kStride samples the writer waits until the
  // reader has seen that very sample (a word in an anonymous shared page: the reader stores the
  // last counter it saw, the writer spins on it), so the reads overlap the writes at least
  // kSamples / kStride times however the scheduler treats the two processes; between two waits
  // the writer runs free and the reader may or may not keep up (that is where a tear would show).
  constexpr uint32_t kSamples = 2000000;
  constexpr uint32_t kStride = 1000;
  void* page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  CHECK(page != MAP_FAILED);
  if (page == MAP_FAILED) return 1;
  uint32_t* seen = static_cast<uint32_t*>(page);
  const pid_t child = fork();
  if (child == 0) {
    Map w;
    const char* wy;
    if (!attach(path, &w, &wy)) _exit(2);
    timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (uint32_t c = 1; c <= kSamples; ++c) {
      write_input(*w.control, make(c));
      for (volatile uint32_t d = 0; d < 64; d = d + 1) {
      }  // a pause, so that reads also fall between writes, not only into them
      if (c % kStride == 0) {
        // The wait ends when the reader has seen c; the time bound only keeps a dead reader from
        // hanging the test (the run is then a failure: exit 3).
        while (__atomic_load_n(seen, __ATOMIC_ACQUIRE) < c) {
          sched_yield();
          timespec t1;
          clock_gettime(CLOCK_MONOTONIC, &t1);
          if (t1.tv_sec - t0.tv_sec > 40) _exit(3);
        }
        clock_gettime(CLOCK_MONOTONIC, &t0);
      }
    }
    _exit(0);
  }
  uint32_t last = 0, reads = 0, missed = 0, changes = 0, torn = 0, back = 0;
  for (;;) {
    int status;
    const bool ended = waitpid(child, &status, WNOHANG) == child;
    for (int i = 0; i < 1000; ++i) {
      Input in;
      ++reads;
      if (!read_input(*m.control, &in, 1)) {
        ++missed;
        continue;
      }
      uint32_t c;
      if (!consistent(in, &c)) ++torn;
      else if (c < last) ++back;
      else if (c != last) {
        ++changes, last = c;
        __atomic_store_n(seen, c, __ATOMIC_RELEASE);
      }
    }
    if (ended) {
      CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
      break;
    }
  }
  printf("tear: %u reads, %u met a write, %u changes seen, %u torn, %u went back, last %u\n",
         reads, missed, changes, torn, back, last);
  CHECK(torn == 0 && back == 0 && last == kSamples);
  CHECK(changes >= kSamples / kStride);   // the reads overlapped the writes: once per handshake at least

  // no wait: input_seq held odd.
  write_input(*m.control, make(77));
  Input keep = make(5);
  store(m.control->input_seq, load(m.control->input_seq) + 1);
  CHECK(!read_input(*m.control, &keep));
  CHECK(keep.pad == make(5).pad && keep.touch_xy == make(5).touch_xy);
  store(m.control->input_seq, load(m.control->input_seq) + 1);
  uint32_t c = 0;
  CHECK(read_input(*m.control, &keep) && consistent(keep, &c) && c == 77);

  latch_tests(*m.control);
  stick_tests();
  event_tests(*m.control);
  gyro_tests(*m.control);
  gravity_tests(*m.control);
  unlink(path);
  if (g_fail) return 1;
  printf("PASS input\n");
  return 0;
}

int live(int argc, char** argv) {
  // live <file> <pad> <touch_xy> <touch_down> [cpad=<x>,<y>] [then=<pad>] -- <command...>
  int dash = 6;
  int cx = 0, cy = 0;
  long then = -1;
  uint32_t events[4], nevents = 0, later_kind = 0;
  long later_at = -1;
  struct At {
    long k;
    Input in;
  } at[16];
  uint32_t nat = 0;
  long marks[8];
  uint32_t nmarks = 0;
  long long g0[3] = {0, 0, 0};
  int v0[3] = {0, 0, 0};
  auto kind = [](const char* s) -> uint32_t {
    return strcmp(s, "home") == 0 ? kEventHome : strcmp(s, "sleep") == 0 ? kEventSleep : 0;
  };
  for (; dash < argc && strcmp(argv[dash], "--") != 0; ++dash) {
    if (sscanf(argv[dash], "cpad=%d,%d", &cx, &cy) == 2) continue;
    if (sscanf(argv[dash], "gyro=%lli,%lli,%lli", &g0[0], &g0[1], &g0[2]) == 3) continue;
    if (sscanf(argv[dash], "grav=%d,%d,%d", &v0[0], &v0[1], &v0[2]) == 3) continue;
    if (strncmp(argv[dash], "then=", 5) == 0) {
      then = strtol(argv[dash] + 5, nullptr, 0);
      continue;
    }
    if (strncmp(argv[dash], "event=", 6) == 0 && nevents < 4 && kind(argv[dash] + 6) != 0) {
      events[nevents++] = kind(argv[dash] + 6);
      continue;
    }
    if (nmarks < 8 && sscanf(argv[dash], "mark=%ld", &marks[nmarks]) == 1) {
      ++nmarks;
      continue;
    }
    long ak = 0;
    unsigned apad = 0, axy = 0, adown = 0;
    int ax = 0, ay = 0;
    long long ag[3] = {0, 0, 0};
    int av[3] = {0, 0, 0};
    const int fields = nat < 16 ? sscanf(argv[dash], "at=%ld:%i:%i:%u:%d,%d:%lli,%lli,%lli:%d,%d,%d", &ak,
                                         &apad, &axy, &adown, &ax, &ay, &ag[0], &ag[1], &ag[2],
                                         &av[0], &av[1], &av[2])
                                : 0;
    if (fields == 6 || fields == 9 || fields == 12) {
      at[nat].k = ak;
      at[nat].in.pad = apad, at[nat].in.touch_xy = axy, at[nat].in.touch_down = adown;
      at[nat].in.cpad = cpad_word(ax, ay);
      at[nat].in.gyro_yaw = uint32_t(ag[0]), at[nat].in.gyro_pitch = uint32_t(ag[1]);
      at[nat].in.gyro_roll = uint32_t(ag[2]);
      at[nat].in.grav_x = av[0], at[nat].in.grav_y = av[1], at[nat].in.grav_z = av[2];
      ++nat;
      continue;
    }
    char* colon = nullptr;
    if (strncmp(argv[dash], "later=", 6) == 0) {
      later_at = strtol(argv[dash] + 6, &colon, 10);
      if (colon != nullptr && *colon == ':' && (later_kind = kind(colon + 1)) != 0) continue;
    }
    dash = argc;
  }
  if (argc < 8 || dash + 1 >= argc) {
    printf("usage: t_input live <file> <pad> <touch_xy> <touch_down> [cpad=<x>,<y>] [then=<pad>] "
           "-- <command...>\n");
    return 1;
  }
  Map m;
  const char* why = "";
  if (!create(argv[2], 2000, &m, &why)) {
    printf("FAIL create: %s\n", why);
    return 1;
  }
  Input in;
  in.pad = uint32_t(strtoul(argv[3], nullptr, 0));
  in.touch_xy = uint32_t(strtoul(argv[4], nullptr, 0));
  in.touch_down = uint32_t(strtoul(argv[5], nullptr, 0));
  in.cpad = cpad_word(cx, cy);
  in.gyro_yaw = uint32_t(g0[0]), in.gyro_pitch = uint32_t(g0[1]), in.gyro_roll = uint32_t(g0[2]);
  in.grav_x = v0[0], in.grav_y = v0[1], in.grav_z = v0[2];
  Latch latch;
  write_sample(*m.control, latch, in);
  if (then >= 0) {
    in.pad = uint32_t(then);
    write_sample(*m.control, latch, in);
  }
  for (uint32_t i = 0; i < nevents; ++i) send_event(*m.control, events[i]);
  const pid_t child = fork();
  if (child == 0) {
    execvp(argv[dash + 1], argv + dash + 1);
    _exit(127);
  }
  uint32_t k = 0, next_at = 0, next_mark = 0;
  for (;;) {
    const uint8_t* record;
    uint32_t size;
    bool bad;
    const Next r = next(m, k, &record, &size, &bad, &why);
    if (r == Next::kFrame) {
      done(m, k++);
      for (; next_at < nat && at[next_at].k == long(k); ++next_at)
        write_sample(*m.control, latch, at[next_at].in);
      for (; next_mark < nmarks && marks[next_mark] == long(k); ++next_mark)
        send_mark(*m.control);
      if (later_kind != 0 && long(k) == later_at) {
        send_event(*m.control, later_kind);
        printf("t_input: event %u written after frame %u\n", later_kind, k);
      }
      continue;
    }
    if (r == Next::kStopped) {
      if (bad) printf("FAIL frame %u: %s\n", k, why);
      break;
    }
    int status;  // kTimeout: a guest that ended without a word (a STOP before its first frame)
    if (waitpid(child, &status, WNOHANG) == child) {
      printf("t_input: %u frames\nt_input: command exit %d\n", k,
             WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
      return 0;
    }
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
  }
  printf("t_input: %u frames\nt_input: command exit %d\n", k,
         WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc >= 2 && strcmp(argv[1], "live") == 0) return live(argc, argv);
  if (argc != 2) {
    printf("usage: t_input <dir> | t_input live <file> <pad> <xy> <down> -- <cmd...>\n");
    return 1;
  }
  return tests(argv[1]);
}
