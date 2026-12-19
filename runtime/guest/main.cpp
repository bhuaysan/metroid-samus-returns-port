// guest <code.elf> [--romfs <file>[:<offset>:<size>]] [--save-dir <dir>] [--frames <n>]
//       [--stop-at-frame <n>] [--input-script <file>] [--svc-trace <file>] [--capture <dir>]
//       [--boundary <file>] [--measure <n>] [--audio-out <file.wav>] [--record-input <file>]
//       [--gx-hash <n>] [--title <option>] [--lever <mask>] [--language <code>]
//
// Loads the decoded 3DS program and runs it natively. --romfs names the RomFS level-3 image:
// a bare file path is the whole file, or <file>:<offset>:<size> a range inside it; without it,
// opening the RomFS stops. --save-dir names the host directory of the SaveData archive;
// "build/save" when none is given. --frames ends the run at the first idle after that many
// VBlank pairs (printed as END); --stop-at-frame stops first at the same point (printed as
// STOP). --input-script names a text file of the buttons, circle pad, touch, gyroscope turn and
// gravity to hold from given frames on; after all arguments are read its "@ romfs" anchors are
// looked up in --romfs. --svc-trace writes every service call to <file> in the format of
// tools/azahar-svctrace.py, with the thread slot plus one and, at SendSyncRequest, the first four
// words of the request and the reply, for tools/trace-diff.py. --capture names a directory that
// receives capture.bin and index.bin, a recording of what the game hands to the GPU frame by
// frame; --boundary names the boundary file the app created (runtime/shared/boundary.h) and
// publishes each finished frame record into its frame queue; --measure names a frame count and,
// with --capture or --boundary, prints the frame time split into stages every that many frames.
// --record-input names a file that receives the input HID took from the app (--boundary without
// --input-script) as an --input-script that replays it; refused with --input-script. --gx-hash
// names a frame interval from 1 to 1000000 and prints the GX fingerprint (the command lists
// handed to the GPU, counted and hashed) every that many frames.
// --title names the title row for an image without one (only "eur"); an image with its own row
// keeps it. --language <code> names the player's language as Android's Locale.getLanguage()
// gives it (2 to 8 letters a-z); cfg:u's language block answers the title's value for it when
// the title offers it, else the title's default. --lever <mask> names experimental levers, one
// bit each; divider 1 (bit 2) and panel (bit 3) have no patch sites recorded for this title
// and are refused by name. --audio-out names a WAV file (32728 Hz, stereo, s16) that receives
// every audio frame the DSP's mixer makes; without it nothing is written, and the run is the
// same.
// Every line this process prints about itself starts with "guest: "; the
// exit code says how the run ended:
//   0  the program called ExitProcess
//   2  the image could not be loaded or patched, an option was refused, or the --capture
//      recording could not be written
//   3  the program issued a service call that has no handler yet, or --stop-at-frame fired
//      (printed as STOP)
//   4  the run reached --frames' VBlank pair (printed as END)
//   5  --boundary: the app asked the guest to stop (printed as END)
//   6  --boundary: the app is gone, found at a wait's timeout (printed as END)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hle/ipc.h"
#include "../hle/state.h"
#include "../hle/svc_handlers.h"
#include "guest.h"
#include "title.h"

__thread GuestCpu g_cpu __attribute__((tls_model("local-exec")));

namespace {
// Test-only path: tests/guest/thumb_ranges supplies its synthetic inclusive ranges as
// "START-END,START-END" in hex through GUEST_TEST_THUMB_RANGES. The real ranges are in the title's
// row (title.cpp); no other caller sets this variable.
constexpr unsigned kMaxTestRanges = 8;
ThumbRange g_test_ranges[kMaxTestRanges];

bool parse_hex(const char*& p, uint32_t* out) {
  if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
  uint32_t value = 0;
  unsigned digits = 0;
  for (;;) {
    const char c = *p;
    unsigned d;
    if (c >= '0' && c <= '9') d = unsigned(c - '0');
    else if (c >= 'a' && c <= 'f') d = unsigned(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') d = unsigned(c - 'A' + 10);
    else break;
    if (value > 0x0FFFFFFFu) return false;
    value = (value << 4) | d;
    ++digits;
    ++p;
  }
  if (digits == 0) return false;
  *out = value;
  return true;
}

bool parse_test_ranges(const char* p, ThumbRange* ranges, uint8_t* count) {
  *count = 0;
  while (*p != '\0') {
    uint32_t first, last;
    if (!parse_hex(p, &first) || *p != '-') return false;
    ++p;
    if (!parse_hex(p, &last) || last < first) return false;
    if (*count == kMaxTestRanges) return false;
    ranges[(*count)++] = {first, last};
    if (*p == ',') {
      ++p;
      if (*p == '\0') return false;
    } else if (*p != '\0') {
      return false;
    }
  }
  return true;
}
}  // namespace

int main(int argc, char** argv) {
  setvbuf(stderr, nullptr, _IOLBF, 0);
  const char* why = "";
  const char* romfs_spec = nullptr;
  const char* save_dir_spec = nullptr;
  const char* frames_spec = nullptr;
  const char* stop_at_spec = nullptr;
  const char* input_script_spec = nullptr;
  const char* record_spec = nullptr;
  const char* svc_trace_spec = nullptr;
  const char* capture_spec = nullptr;
  const char* boundary_spec = nullptr;
  const char* audio_out_spec = nullptr;
  const char* title_option = nullptr;
  const char* language = nullptr;
  const char* state_load_spec = nullptr;
  bool state_saves = false;
  bool measure = false;
  bool gx_hash = false;
  bool lever = false;
  bool usage = argc < 2;
  for (int i = 2; !usage && i < argc;) {
    if (strcmp(argv[i], "--romfs") == 0) {
      if (romfs_spec != nullptr) {
        fprintf(stderr, "guest: FAIL romfs: duplicate --romfs\n");
        usage = true;
        break;
      }
      if (i + 1 >= argc) {
        fprintf(stderr, "guest: FAIL romfs: missing value\n");
        usage = true;
        break;
      }
      romfs_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--save-dir") == 0) {
      if (save_dir_spec != nullptr) {
        fprintf(stderr, "guest: FAIL save-dir: duplicate --save-dir\n");
        usage = true;
        break;
      }
      if (i + 1 >= argc) {
        fprintf(stderr, "guest: FAIL save-dir: missing value\n");
        usage = true;
        break;
      }
      save_dir_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--frames") == 0) {
      if (frames_spec != nullptr) {
        fprintf(stderr, "guest: FAIL frames: duplicate --frames\n");
        usage = true;
        break;
      }
      if (i + 1 >= argc) {
        fprintf(stderr, "guest: FAIL frames: missing value\n");
        usage = true;
        break;
      }
      frames_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--stop-at-frame") == 0) {
      if (stop_at_spec != nullptr) {
        fprintf(stderr, "guest: FAIL stop-at-frame: duplicate --stop-at-frame\n");
        usage = true;
        break;
      }
      if (i + 1 >= argc) {
        fprintf(stderr, "guest: FAIL stop-at-frame: missing value\n");
        usage = true;
        break;
      }
      stop_at_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--input-script") == 0 && input_script_spec == nullptr) {
      if (i + 1 >= argc) {
        fprintf(stderr, "guest: FAIL input-script: missing value\n");
        usage = true;
        break;
      }
      input_script_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--record-input") == 0 && record_spec == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      record_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--svc-trace") == 0) {
      if (svc_trace_spec != nullptr) {
        fprintf(stderr, "guest: FAIL svc-trace: duplicate --svc-trace\n");
        usage = true;
        break;
      }
      if (i + 1 >= argc) {
        fprintf(stderr, "guest: FAIL svc-trace: missing value\n");
        usage = true;
        break;
      }
      svc_trace_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--capture") == 0 && capture_spec == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      capture_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--boundary") == 0 && boundary_spec == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      boundary_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--audio-out") == 0 && audio_out_spec == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      audio_out_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--measure") == 0 && !measure) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      measure = true;
      if (!capture_measure_set(argv[i + 1], &why)) {
        fprintf(stderr, "guest: FAIL measure: %s\n", why);
        return 2;
      }
      i += 2;
    } else if (strcmp(argv[i], "--state-save-at") == 0 && !state_save_wanted()) {
      if (i + 2 >= argc) {
        usage = true;
        break;
      }
      if (!state_save_set(argv[i + 1], argv[i + 2], &why)) {
        fprintf(stderr, "guest: FAIL state-save-at: %s\n", why);
        return 2;
      }
      i += 3;
    } else if (strcmp(argv[i], "--state-load") == 0 && state_load_spec == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      state_load_spec = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--state-saves") == 0 && !state_saves) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      state_saves = true;
      if (!state_saves_set(argv[i + 1], &why)) {
        fprintf(stderr, "guest: FAIL state-saves: %s\n", why);
        return 2;
      }
      i += 2;
    } else if (strcmp(argv[i], "--gx-hash") == 0 && !gx_hash) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      gx_hash = true;
      if (!hid_input_gx_hash_set(argv[i + 1], &why)) {
        fprintf(stderr, "guest: FAIL gx-hash: %s\n", why);
        return 2;
      }
      i += 2;
    } else if (strcmp(argv[i], "--title") == 0 && title_option == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      title_option = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--lever") == 0 && !lever) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      lever = true;
      if (!lever_set(argv[i + 1], &why)) {
        fprintf(stderr, "guest: FAIL lever: %s\n", why);
        return 2;
      }
      i += 2;
    } else if (strcmp(argv[i], "--language") == 0 && language == nullptr) {
      if (i + 1 >= argc) {
        usage = true;
        break;
      }
      language = argv[i + 1];
      if (!title_language_ok(language)) {
        fprintf(stderr, "guest: FAIL language: %s is not a language code (2 to 8 letters a-z)\n",
                language);
        return 2;
      }
      i += 2;
    } else {
      usage = true;
      break;
    }
  }
  if (!usage && input_script_spec != nullptr && record_spec != nullptr) {
    fprintf(stderr, "guest: FAIL record-input: with --input-script the script is the record\n");
    return 2;
  }
  if (!usage && record_spec != nullptr && state_load_spec != nullptr) {
    fprintf(stderr, "guest: FAIL record-input: a run loaded from a state is not recorded (its recording would not replay from the start)\n");
    return 2;
  }
  if (!usage && state_saves && state_load_spec == nullptr) {
    fprintf(stderr, "guest: FAIL state-saves: only with --state-load\n");
    return 2;
  }
  if (usage) {
    fprintf(stderr,
            "usage: guest <code.elf> [--romfs <file>[:<offset>:<size>]] [--save-dir <dir>] "
            "[--frames <n>] [--stop-at-frame <n>] [--input-script <file>] [--svc-trace <file>] "
            "[--capture <dir>] [--boundary <file>] [--measure <n>] [--audio-out <file.wav>] "
            "[--record-input <file>] [--gx-hash <n>] [--state-save-at <frame> <dir>] "
            "[--state-load <dir>] [--state-saves live|copy] [--title <option>] [--lever <mask>] "
            "[--language <code>]\n");
    return 2;
  }
  if (audio_out_spec != nullptr && !dsp_audio_out_set(audio_out_spec, &why)) {
    fprintf(stderr, "guest: FAIL audio-out: %s\n", why);
    return 2;
  }
  if (romfs_spec != nullptr && !fs_romfs_set(romfs_spec, &why)) {
    fprintf(stderr, "guest: FAIL romfs: %s\n", why);
    return 2;
  }
  if (!fs_save_dir_set(save_dir_spec != nullptr ? save_dir_spec : "build/save", &why)) {
    fprintf(stderr, "guest: FAIL save-dir: %s\n", why);
    return 2;
  }
  if (frames_spec != nullptr && !threads_frames_set(frames_spec, &why)) {
    fprintf(stderr, "guest: FAIL frames: %s\n", why);
    return 2;
  }
  if (stop_at_spec != nullptr && !threads_stop_at_set(stop_at_spec, &why)) {
    fprintf(stderr, "guest: FAIL stop-at-frame: %s\n", why);
    return 2;
  }
  if (svc_trace_spec != nullptr && !svc_trace_file_set(svc_trace_spec)) {
    fprintf(stderr, "guest: FAIL svc-trace: cannot create the file\n");
    return 2;
  }
  if (input_script_spec != nullptr && !hid_input_script_set(input_script_spec, &why)) {
    fprintf(stderr, "guest: FAIL input-script: %s\n", why);
    return 2;
  }
  if (input_script_spec != nullptr && !hid_input_script_resolve(&why)) {
    fprintf(stderr, "guest: FAIL input-script: %s\n", why);
    return 2;
  }
  if (record_spec != nullptr && !hid_input_record_set(record_spec, &why)) {
    fprintf(stderr, "guest: FAIL record-input: %s\n", why);
    return 2;
  }
  if (record_spec != nullptr) fprintf(stderr, "guest: record-input %s\n", record_spec);
  Image image;
  if (!load_image(argv[1], &image, &why)) {
    fprintf(stderr, "guest: FAIL load: %s\n", why);
    return 2;
  }
  fprintf(stderr, "guest: image exec 0x%08x+0x%x end 0x%08x entry 0x%08x stack 0x%x\n",
          unsigned(image.exec_addr), unsigned(image.exec_size), unsigned(image.image_end),
          unsigned(image.entry), unsigned(image.stack_size));
  // The title: the row of the decoded image's hash (title.h), before anything patches it.
  const uint64_t image_hash = state_image_hash(image);
  const Title* title = title_by_hash(image_hash);
  if (title_option != nullptr) {
    const Title* named = title_by_option(title_option);
    if (named == nullptr) {
      fprintf(stderr, "guest: FAIL title: no row is named %s (eur)\n", title_option);
      return 2;
    }
    if (title != nullptr && title != named) {
      fprintf(stderr, "guest: FAIL title: this image is %s's code.elf, not %s's\n", title->name,
              named->name);
      return 2;
    }
    title = named;
  }
  if (title != nullptr) fprintf(stderr, "guest: title %s\n", title->name);
  else fprintf(stderr, "guest: title none: image 0x%016llx is not a known title (runtime/guest/title.cpp)\n",
               (unsigned long long)image_hash);
  cfg_title_set(title != nullptr, image_hash, title ? title->cfg_region : 0,
                title ? title_language(*title, language) : 0);
  // The divider and panel levers need title-specific patch sites; this port's title row records
  // none, so a request is refused by name rather than ignored.
  if ((lever_mask() & kLeverDivider1) != 0) {
    if (title == nullptr)
      fprintf(stderr, "guest: FAIL lever: divider 1: image 0x%016llx is not a known title (runtime/guest/title.cpp)\n",
              (unsigned long long)image_hash);
    else
      fprintf(stderr, "guest: FAIL lever: divider 1: no patch sites are recorded for %s (runtime/guest/title.cpp)\n",
              title->name);
    return 2;
  }
  if ((lever_mask() & kLeverPanel) != 0) {
    if (title == nullptr)
      fprintf(stderr, "guest: FAIL lever: panel: image 0x%016llx is not a known title (runtime/guest/title.cpp)\n",
              (unsigned long long)image_hash);
    else
      fprintf(stderr, "guest: FAIL lever: panel: no patch sites are recorded for %s (runtime/guest/title.cpp)\n",
              title->name);
    return 2;
  }
  Title test_title{};
  const char* const test_ranges = getenv("GUEST_TEST_THUMB_RANGES");
  if (test_ranges != nullptr) {
    if (!parse_test_ranges(test_ranges, g_test_ranges, &test_title.thumb_range_count)) {
      fprintf(stderr, "guest: FAIL option: invalid GUEST_TEST_THUMB_RANGES\n");
      return 2;
    }
    if (test_title.thumb_range_count != 0) test_title.thumb_ranges = g_test_ranges;
    title = &test_title;
  }
  PatchStats st;
  if (!apply_patches(image, title, &st, &why)) {
    fprintf(stderr, "guest: FAIL patch: %s\n", why);
    return 2;
  }
  hle_init();   // fills the system pages while they are still writable
  if (!protect_image(&why)) {
    fprintf(stderr, "guest: FAIL patch: %s\n", why);
    return 2;
  }
  fprintf(stderr, "guest: patch svc=%u tls=%u barrier=%u cond_svc_like=%u stub_bytes=%u\n", st.svc,
          st.tls, st.barrier, st.cond_svc_like, st.stub_bytes);
  fprintf(stderr, "guest: net seccomp=%s\n", install_svc_net() ? "on" : "off");
  if (state_save_wanted() || state_load_spec != nullptr || boundary_spec != nullptr)
    state_image_set(image);
  if (state_load_spec != nullptr &&
      !state_load(state_load_spec, capture_spec != nullptr || boundary_spec != nullptr, &why)) {
    fprintf(stderr, "guest: FAIL state-load: %s\n", why);
    return 2;
  }
  // Before capture_set/capture_boundary_set: their SIGSEGV write tracking keeps the action it
  // finds and goes to it for a fault not its own, which is then the kept ring's writer (svc.cpp).
  fault_stop_install();
  if (boundary_spec != nullptr) svc_trace_in_memory();
  if (capture_spec != nullptr) {
    if (!capture_set(capture_spec, &why)) {
      fprintf(stderr, "guest: FAIL capture: %s\n", why);
      return 2;
    }
    fprintf(stderr, "guest: capture %s\n", capture_spec);
  }
  if (boundary_spec != nullptr) {
    if (!capture_boundary_set(boundary_spec, &why)) {
      fprintf(stderr, "guest: FAIL boundary: %s\n", why);
      return 2;
    }
    fprintf(stderr, "guest: boundary %s\n", boundary_spec);
  }
  if (state_load_spec != nullptr) state_run_loaded();
  g_cpu.guest_tls = kTlsBase;   // the main thread owns the first thread-local block
  fprintf(stderr, "guest: enter pc=0x%08x sp=0x%08x\n", unsigned(image.entry), unsigned(kStackTop));
  guest_enter(image.entry, kStackTop, 0);
}
