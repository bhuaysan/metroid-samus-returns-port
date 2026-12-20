// pica-live: the boundary's 64-bit reader on the host. It is what the app does on the device,
// headless: creates the boundary file, starts the guest command, and renders every frame the
// guest publishes through runtime/pica as it arrives.
//
//   pica-live <boundary-file> <out-dir> <wait-ms> [options] -- <cmd...>
//
// <cmd...> is run with the boundary file already made (it must pass --boundary <boundary-file>
// to the guest). For frame k the screens are written as <out-dir>/top-<k>.png and
// <out-dir>/bottom-<k>.png (as pica-replay writes them, replay.h Shot) once a DisplayTransfer
// has loaded them, and the line "frame <k> bytes <size> crc32 <8 hex>" of the slot's record goes
// to <out-dir>/frames.txt. Every wait on either side ends after <wait-ms> (boundary.h wait_ms).
// Options (each at most once; --stop-after and --die-after not together):
//   --stop-after n  after n frames, once the guest has filled the ring and waits, the reader asks
//                   it to stop and prints "pica-live: stop answered after <us> us"
//   --die-after n   after n frames the reader exits at once (status 0), leaving the guest behind
//   --digest        no PNGs: for each frame whose two screens are loaded the line "frame <k> top
//                   <crc32> bottom <crc32>" goes to <out-dir>/digests.txt (pica-replay digest's)
//   --state <dir>   the session starts from <dir>/renderer.bin and the boundary file from its
//                   frame (create's first_frame); <cmd...> must load the same state
//                   (--state-load <dir>)
//   --request <k> save|load <dir>
//                   after frame k the app's request (boundary.h request_state), once; the
//                   guest's answer is printed ("pica-live: state request answered <result>").
//                   On a load answered kStateLoading the guest ends (exit 7) and pica-live does
//                   what the app does: a new boundary file from the state's frame, the session
//                   from <dir>/renderer.bin, and <cmd...> started again with "--state-load
//                   <dir>" appended ("pica-live: restarted from <dir> at frame <n>").
// Whenever the guest asks for the renderer's part of a state (a save with --boundary), it is
// written as <renderer_path>/renderer.bin from the session (replay.h session_save) and the ask
// answered: "pica-live: renderer state for frame <n> written" or "... not written: <why>".
// Last lines: "pica-live: <k> frames, timeouts guest <g> app <a>, audio timeouts <t> dropped <d>,
// run_state <s> exit_code <c>" (k: the frame after the last one read; audio: the guest's
// audio_timeouts/audio_dropped, as the app's END) and "pica-live: command exit <code>". Exit 0
// when the replay of every frame ended without a STOP or FAIL and the protocol held; 1 otherwise
// ("pica-live: FAIL ..." or the STOP line); 2 for a usage error.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../../shared/boundary.h"
#include "egl.h"
#include "png.h"
#include "replay.h"

namespace {

uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000 + uint64_t(t.tv_nsec) / 1000;
}

int usage() {
  fprintf(stderr, "usage: pica-live <boundary-file> <out-dir> <wait-ms> [--stop-after <n> | --die-after <n>] "
                  "[--digest] [--state <dir>] [--request <k> save|load <dir>] -- <cmd...>\n");
  return 2;
}

// Waits for the command to end; its exit code, or 128 + its signal.
int reap(pid_t child) {
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

pid_t spawn(char** cmd) {
  const pid_t child = fork();
  if (child == 0) {
    execvp(cmd[0], cmd);
    _exit(127);
  }
  return child;
}

// The session for a run from the start, or from a state's renderer.bin (its frame in *first).
Session* open_session(const char* state, uint32_t* first) {
  *first = 0;
  if (state == nullptr) return session_open();
  char path[4096];
  snprintf(path, sizeof path, "%s/renderer.bin", state);
  return session_open_state(path, first);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 6) return usage();
  const char* file = argv[1];
  const char* out = argv[2];
  const uint32_t wait_ms = uint32_t(strtoul(argv[3], nullptr, 10));
  int i = 4;
  long stop_after = -1, die_after = -1, request_at = -1;
  bool digest = false;
  const char* state = nullptr;
  const char* request_dir = nullptr;
  uint32_t request_kind = 0;
  while (i < argc && strcmp(argv[i], "--") != 0) {
    if (strcmp(argv[i], "--stop-after") == 0 && i + 1 < argc && stop_after < 0 && die_after < 0) {
      stop_after = strtol(argv[i + 1], nullptr, 10), i += 2;
    } else if (strcmp(argv[i], "--die-after") == 0 && i + 1 < argc && stop_after < 0 && die_after < 0) {
      die_after = strtol(argv[i + 1], nullptr, 10), i += 2;
    } else if (strcmp(argv[i], "--digest") == 0 && !digest) {
      digest = true, i += 1;
    } else if (strcmp(argv[i], "--state") == 0 && i + 1 < argc && state == nullptr) {
      state = argv[i + 1], i += 2;
    } else if (strcmp(argv[i], "--request") == 0 && i + 3 < argc && request_at < 0 &&
               (strcmp(argv[i + 2], "save") == 0 || strcmp(argv[i + 2], "load") == 0)) {
      request_at = strtol(argv[i + 1], nullptr, 10);
      request_kind = strcmp(argv[i + 2], "save") == 0 ? boundary::kStateSave : boundary::kStateLoad;
      request_dir = argv[i + 3];
      i += 4;
    } else {
      return usage();
    }
  }
  if (wait_ms == 0 || i >= argc || i + 1 >= argc) return usage();
  // The command, with room for the "--state-load <dir>" of a restart and the terminating NULL.
  const int cmd_n = argc - i - 1;
  char** cmd = static_cast<char**>(calloc(size_t(cmd_n) + 3, sizeof(char*)));
  if (cmd == nullptr) return 2;
  for (int j = 0; j < cmd_n; ++j) cmd[j] = argv[i + 1 + j];
  setvbuf(stdout, nullptr, _IOLBF, 0);
  mkdir(out, 0755);
  char path[4096];
  snprintf(path, sizeof path, "%s/frames.txt", out);
  FILE* frames = fopen(path, "w");
  FILE* digests = nullptr;
  if (digest) {
    snprintf(path, sizeof path, "%s/digests.txt", out);
    digests = fopen(path, "w");
  }
  const char* why = "";
  if (!headless::open(&why)) {
    printf("pica-live: FAIL EGL: %s\n", why);
    return 1;
  }
  uint32_t k = 0;
  Session* session = open_session(state, &k);
  if (session == nullptr) {
    printf("pica-live: FAIL %s\n", state != nullptr ? session_line(nullptr) : "out of memory");
    return 1;
  }
  boundary::Map m;
  if (frames == nullptr || (digest && digests == nullptr) ||
      !boundary::create(file, wait_ms, &m, &why, false, boundary::kAudioHighWater, k)) {
    printf("pica-live: FAIL %s%s\n", frames == nullptr || (digest && digests == nullptr) ? "cannot write in " : "",
           frames == nullptr || (digest && digests == nullptr) ? out : why);
    return 1;
  }
  pid_t child = spawn(cmd);
  bool ok = true, exited = false;
  int code = -1;
  bool requested = false;
  static uint8_t shown[400 * 240 * 4];
  for (;;) {
    boundary::Control& c = *m.control;
    const uint8_t* record;
    uint32_t size;
    bool bad;
    const boundary::Next r = boundary::next(m, k, &record, &size, &bad, &why);
    if (r == boundary::Next::kTimeout) {
      // The guest process may have died without a word (a crash): then nothing more comes.
      int status;
      if (waitpid(child, &status, WNOHANG) == child) {
        exited = true;
        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        break;
      }
      continue;
    }
    if (r == boundary::Next::kAsk) {
      // The guest has published every frame before the state's and waits for this answer.
      uint32_t frame = 0;
      char dir[boundary::kStatePathBytes];
      const uint32_t count = boundary::renderer_asked(c, &frame, dir);
      char bin[boundary::kStatePathBytes + 16];
      snprintf(bin, sizeof bin, "%s/renderer.bin", dir);
      bool written = false;
      if (frame != k) printf("pica-live: renderer state for frame %u not written: the session is at frame %u\n", frame, k);
      else if (!session_save(session, bin)) printf("pica-live: renderer state for frame %u not written: %s\n", frame, session_line(session));
      else written = true, printf("pica-live: renderer state for frame %u written\n", frame);
      boundary::renderer_answer(m, count, written);
      continue;
    }
    if (r == boundary::Next::kStopped) {
      if (bad) {
        printf("pica-live: FAIL frame %u: %s\n", k, why);
        boundary::request_stop(m);  // the guest must not wait for ever on a ring nobody reads
      }
      ok = ok && !bad;
      // A load the guest accepted: what the app does (boundary.h, "Savestates").
      const uint32_t answer = boundary::load(c.guest_state);
      if (ok && requested && request_kind == boundary::kStateLoad &&
          (answer & 0xFF) == boundary::kStateLoading && c.exit_code == 7) {
        code = reap(child);
        if (code != 7) {
          printf("pica-live: FAIL the guest answered the load and exited %d, not 7\n", code);
          ok = false;
          exited = true;
          break;
        }
        printf("pica-live: state request answered %u\n", answer & 0xFF);
        printf("pica-live: %u frames, timeouts guest %u app %u, run_state %u exit_code %d\n", k,
               c.guest_timeouts, c.app_timeouts, c.run_state, c.exit_code);
        munmap(m.base, boundary::kFileBytes);
        close(m.fd);
        session_close(session);
        session = open_session(request_dir, &k);
        if (session == nullptr) {
          printf("pica-live: FAIL %s\n", session_line(nullptr));
          return 1;
        }
        if (!boundary::create(file, wait_ms, &m, &why, false, boundary::kAudioHighWater, k)) {
          printf("pica-live: FAIL %s\n", why);
          return 1;
        }
        cmd[cmd_n] = const_cast<char*>("--state-load");
        cmd[cmd_n + 1] = const_cast<char*>(request_dir);
        child = spawn(cmd);
        printf("pica-live: restarted from %s at frame %u\n", request_dir, k);
        requested = false;
        request_at = -1;
        continue;
      }
      break;
    }
    const int rc = session_frame(session, record, size, k, nullptr);
    fprintf(frames, "frame %u bytes %u crc32 %08X\n", k, size, png::crc32(record, size));
    boundary::done(m, k);
    if (rc != 0) {
      printf("%s%s\n", rc == 2 ? "pica-live: FAIL " : "", session_line(session));
      ok = false;
      boundary::request_stop(m);
      break;
    }
    // The screens are written once a DisplayTransfer has loaded both (replay.h, session_shot).
    uint32_t rows;
    if (digest) {
      if (session_screen_loaded(session, 0) && session_screen_loaded(session, 1)) {
        uint32_t crc[2] = {};
        for (int s = 0; s < 2; ++s) {
          const uint8_t* p = session_screen(session, s, &rows);
          if (p == nullptr) continue;
          screen_shown(p, rows, shown);
          crc[s] = png::crc32(shown, size_t(rows) * 240 * 4);
        }
        fprintf(digests, "frame %u top %08X bottom %08X\n", k, crc[0], crc[1]);
      }
    } else {
      char top[4096], bottom[4096];
      snprintf(top, sizeof top, "%s/top-%u.png", out, k);
      snprintf(bottom, sizeof bottom, "%s/bottom-%u.png", out, k);
      const Shot shot = {k, {top, bottom}};
      if (session_screen(session, 0, &rows) != nullptr && session_screen(session, 1, &rows) != nullptr &&
          !session_shot(session, &shot)) {
        printf("pica-live: FAIL %s\n", session_line(session));
        ok = false;
        boundary::request_stop(m);
        break;
      }
    }
    ++k;
    if (request_at >= 0 && k == uint32_t(request_at) + 1 && !requested) {
      if (!boundary::request_state(c, request_kind, request_dir)) {
        printf("pica-live: FAIL the request's directory does not fit\n");
        ok = false;
        boundary::request_stop(m);
        break;
      }
      requested = true;
    }
    if (requested && request_kind == boundary::kStateSave && (boundary::load(c.guest_state) >> 8) == (c.app_state >> 8)) {
      printf("pica-live: state request answered %u\n", boundary::load(c.guest_state) & 0xFF);
      requested = false;
      request_at = -1;
    }
    if (die_after >= 0 && k == uint32_t(die_after)) {
      fclose(frames);
      printf("pica-live: dying after %u frames\n", k);
      _exit(0);
    }
    if (stop_after >= 0 && k == uint32_t(stop_after)) {
      // The guest fills the ring and waits on it; then the stop must wake it at once.
      while (boundary::load(c.part_seq) - boundary::load(c.part_done) < boundary::kFrameSlots && boundary::load(c.run_state) != boundary::kStopped) {
        struct timespec t = {0, 1000000};
        nanosleep(&t, nullptr);
      }
      struct timespec t = {0, 50000000};
      nanosleep(&t, nullptr);
      const uint64_t t0 = now_us();
      boundary::request_stop(m);
      for (;;) {
        const uint32_t seen = boundary::load(c.guest_signal);
        if (boundary::load(c.run_state) == boundary::kStopped) break;
        if (!boundary::wait(c.guest_signal, seen, c.wait_ms)) boundary::store(c.app_timeouts, c.app_timeouts + 1);
      }
      printf("pica-live: stop answered after %llu us\n", (unsigned long long)(now_us() - t0));
      break;
    }
  }
  boundary::Control& c = *m.control;
  fclose(frames);
  if (digests != nullptr) fclose(digests);
  if (!exited) code = reap(child);
  if (requested) {
    const uint32_t answer = boundary::load(c.guest_state);
    if ((answer >> 8) == (c.app_state >> 8)) printf("pica-live: state request answered %u\n", answer & 0xFF);
    else printf("pica-live: state request not answered\n");
  }
  // A clean end has read every frame the guest published; --stop-after stops reading on purpose
  // and leaves the ring's frames unread.
  if (ok && stop_after < 0 && k != boundary::load(c.frame_seq)) {
    printf("pica-live: FAIL frames read %u, published %u\n", k, boundary::load(c.frame_seq));
    ok = false;
  }
  printf("pica-live: %u frames, timeouts guest %u app %u, audio timeouts %u dropped %u, run_state %u "
         "exit_code %d\n",
         k, c.guest_timeouts, c.app_timeouts, boundary::load(c.audio_timeouts),
         boundary::load(c.audio_dropped), c.run_state, c.exit_code);
  printf("pica-live: command exit %d\n", code);
  session_close(session);
  return ok ? 0 : 1;
}
