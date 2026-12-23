// msr-linux's command line (cli.h).
#include "cli.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "blit.h"
#include "message.h"

namespace cli {

namespace {
bool number(const char* s, int lo, int hi, int* out) {
  if (s == nullptr || *s == '\0') return false;
  char* end = nullptr;
  const long v = strtol(s, &end, 10);
  if (*end != '\0' || v < lo || v > hi) return false;
  *out = int(v);
  return true;
}
}  // namespace

const char* usage() {
  return "usage: msr-linux --files DIR --image NAME --romfs FILE:OFFSET:SIZE [options]\n"
         "  --files DIR      the run's directory (boundary file, guest.log, saves, shader cache)\n"
         "  --libs DIR       the directory holding the guest as libguest.so (default: --files)\n"
         "  --image NAME     the game's code.elf, a file in --files\n"
         "  --romfs SPEC     FILE:OFFSET:SIZE, FILE an absolute path (OFFSET and SIZE then decimal)\n"
         "                   or a name in --files\n"
         "  --save NAME      the save directory, a name in --files (default: save)\n"
         "  --state NAME     start from the savestate NAME in --files' states/ (default: the boot)\n"
         "  --card PATH      the DRM device (default: /dev/dri/card0)\n"
         "  --top NAME       the connector of the 3DS top screen (default: DSI-2)\n"
         "  --bottom NAME    the connector of the bottom screen (default: DSI-1)\n"
         "  --frames N       end after N guest frames (default: 0, no limit)\n"
         "  --language XX    the game's language, 2 to 8 letters a-z (default: the game's)\n"
         "  --lever N        the levers mask (default: -1, the ship layout, 56; 24: linked pairs)\n"
         "  --native N       0 1x, 1 each screen at its size on its panel, 2 twice (default: -1, 2x)\n"
         "  --render TWxTH:BWxBH  with --native 1: the top's and the bottom's size instead\n"
         "  --smooth N       1: an upscaled screen's panel pixels are area means (default: 0, sharp)\n"
         "  --shot N         from guest frame N each panel's picture once into --files, as\n"
         "                   shot-top.ppm and shot-bottom.ppm (default: 0, none)\n"
         "                   and the in-game menu's pictures, each time it is drawn, as\n"
         "                   shot-menu-top.ppm and shot-menu-bottom.ppm\n"
         "  --pica-stop-frame N  the first draw at or after guest frame N stops as one the\n"
         "                   renderer cannot draw: a test of the player's mode (default: 0, none)\n"
         "  --place N        the threads' placement bits (default: 3)\n"
         "  --flip N         2: held page flips submitted by a thread of their own, 1: both panels'\n"
         "                   together in the bottom's present, 0: each in its own (default: 2)\n"
         "  --input NAME     the guest's input script, a name in --files (a scripted run)\n"
         "  --pan-debug S    PAN_MESA_DEBUG for the Panfrost driver; -: the environment's\n"
         "                   (default: -), e.g. noafbc\n"
         "  --profile N      1: the WINDOW, LATE and MEASURE lines of a profiled run (default: 0)\n"
         "  --profile-off M  the profile's parts left out, a mask: 1 GPU timer queries, 2 replay\n"
         "                   stages, 4 guest stage log, 8 LATE lines, 16 display clock extras\n"
         "                   (default: 1; the on-time, WINDOW, LEDGER, MEASURE lines stay)\n"
         "  --warmup S       seconds before the measure window (default: 0)\n"
         "  --measure S      the measure window in seconds (default: 0, none)\n"
         "  --audio N        1: the game's sound, which paces it in real time; 0: none (default: 1)\n"
         "  --audio-device NAME  the ALSA playback PCM (default: default, the system's output)\n"
         "  --audio-hw N     the guest's sound ahead of the sink, in audio frames (1-32, default: 16)\n"
         "  --audio-buffer MS  the ALSA buffer asked for (10-500, default: 40)\n"
         "  --stretch N      1: a slow guest's sound plays slower at its pitch; 0: with gaps (default: 1)\n"
         "  --touch PATH     the bottom touchscreen: the one whose sysfs path holds PATH\n"
         "                   (default: fe5e0000.i2c)\n"
         "  --input-log N    1: a log line for every input event of the devices used (default: 0)\n"
         "  --input-check S  no game: log the input devices found and every event for S seconds\n"
         "  --message TEXT   no game: TEXT on the top panel until a key answers; prints key=NAME\n"
         "                   (exit 0), key=none when the time runs out (exit 3)\n"
         "  --message-keys LIST  the keys that answer: a,b,x,y,l,r,start,select,up,down,left,\n"
         "                   right or any (default: a); the home key always answers\n"
         "  --message-bottom TEXT  the bottom panel's text (default: the keys, \"Press A\")\n"
         "  --message-timeout S  seconds until key=none (default: 600; 0: no limit)\n";
}

int parse(int argc, char** argv, Options* o, char* err, size_t err_size) {
  *o = Options();
  for (int i = 1; i < argc; ++i) {
    const char* a = argv[i];
    if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) return 1;
    const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
    if (v == nullptr) {
      snprintf(err, err_size, "msr-linux: %s needs a value", a);
      return 2;
    }
    ++i;
    if (strcmp(a, "--files") == 0) o->files = v;
    else if (strcmp(a, "--libs") == 0) o->libs = v;
    else if (strcmp(a, "--image") == 0) o->image = v;
    else if (strcmp(a, "--romfs") == 0) o->romfs = v;
    else if (strcmp(a, "--save") == 0) o->save = v;
    else if (strcmp(a, "--state") == 0) o->state = v;
    else if (strcmp(a, "--card") == 0) o->card = v;
    else if (strcmp(a, "--top") == 0) o->top = v;
    else if (strcmp(a, "--bottom") == 0) o->bottom = v;
    else if (strcmp(a, "--language") == 0) o->language = v;
    else if (strcmp(a, "--input") == 0) o->input = v;
    else if (strcmp(a, "--audio-device") == 0) o->audio_device = v;
    else if (strcmp(a, "--pan-debug") == 0) o->pan_debug = v;
    else if (strcmp(a, "--touch") == 0) o->touch = v;
    else if (strcmp(a, "--render") == 0) {
      int r[4] = {0, 0, 0, 0}, used = 0;
      const bool ok = sscanf(v, "%4dx%4d:%4dx%4d%n", &r[0], &r[1], &r[2], &r[3], &used) == 4 &&
                      v[used] == '\0';
      for (int k = 0; k < 4; ++k)
        if (!ok || r[k] < 240 || r[k] > 2048) {
          snprintf(err, err_size, "msr-linux: --render %s is not TWxTH:BWxBH with sizes from 240 to 2048", v);
          return 2;
        }
      memcpy(o->render, r, sizeof r);
    }
    else if (strcmp(a, "--message") == 0) o->message = v;
    else if (strcmp(a, "--message-bottom") == 0) o->message_bottom = v;
    else if (strcmp(a, "--message-keys") == 0) o->message_keys = v;
    else if (int* to = strcmp(a, "--frames") == 0    ? &o->frames
                       : strcmp(a, "--lever") == 0   ? &o->lever
                       : strcmp(a, "--native") == 0  ? &o->native
                       : strcmp(a, "--smooth") == 0  ? &o->smooth
                       : strcmp(a, "--shot") == 0  ? &o->shot
                       : strcmp(a, "--pica-stop-frame") == 0 ? &o->pica_stop_frame
                       : strcmp(a, "--place") == 0   ? &o->place
                       : strcmp(a, "--flip") == 0    ? &o->flip
                       : strcmp(a, "--profile") == 0 ? &o->profile
                       : strcmp(a, "--profile-off") == 0 ? &o->profile_off
                       : strcmp(a, "--warmup") == 0  ? &o->warmup
                       : strcmp(a, "--measure") == 0 ? &o->measure
                       : strcmp(a, "--audio") == 0   ? &o->audio
                       : strcmp(a, "--audio-hw") == 0 ? &o->audio_hw
                       : strcmp(a, "--audio-buffer") == 0 ? &o->audio_buffer_ms
                       : strcmp(a, "--stretch") == 0 ? &o->stretch
                       : strcmp(a, "--input-log") == 0 ? &o->input_log
                       : strcmp(a, "--input-check") == 0 ? &o->input_check
                       : strcmp(a, "--message-timeout") == 0 ? &o->message_timeout
                                                     : nullptr;
             to != nullptr) {
      const int lo = to == &o->lever || to == &o->native ? -1
                     : to == &o->audio_hw ? 1 : to == &o->audio_buffer_ms ? 10 : 0;
      const int hi = to == &o->audio_hw ? 32 : to == &o->audio_buffer_ms ? 500
                     : to == &o->input_check || to == &o->message_timeout ? 3600
                     : to == &o->profile || to == &o->flip ? 2 : to == &o->audio || to == &o->stretch || to == &o->input_log || to == &o->smooth ? 1 : to == &o->profile_off ? int(core::kProfileOffAll) : 999999999;
      if (!number(v, lo, hi, to)) {
        snprintf(err, err_size, "msr-linux: %s %s is not a number from %d to %d", a, v, lo, hi);
        return 2;
      }
    } else {
      snprintf(err, err_size, "msr-linux: unknown option %s", a);
      return 2;
    }
  }
  if (o->input_check > 0) return 0;  // no run: nothing else is needed
  if (o->message != nullptr) {
    uint32_t mask = 0;
    if (!message::parse_keys(o->message_keys, &mask)) {
      snprintf(err, err_size, "msr-linux: --message-keys %s names an unknown key", o->message_keys);
      return 2;
    }
    return 0;  // no run either
  }
  const char* missing = o->files == nullptr ? "--files" : o->image == nullptr ? "--image"
                        : o->romfs == nullptr ? "--romfs" : nullptr;
  if (missing != nullptr) {
    snprintf(err, err_size, "msr-linux: %s is missing", missing);
    return 2;
  }
  if (o->files[0] != '/') {
    snprintf(err, err_size, "msr-linux: --files %s is not an absolute path", o->files);
    return 2;
  }
  if (o->state[0] != '\0' && o->input[0] != '\0') {
    snprintf(err, err_size, "msr-linux: --state and --input exclude each other: the state "
             "holds no input script");
    return 2;
  }
  if (o->libs == nullptr) o->libs = o->files;
  return 0;
}

core::Start start(const Options& o) {
  core::Start a = {};
  a.top_display = 0, a.bottom_display = 1;
  a.files = o.files, a.libs = o.libs;
  // Main.java's values for a player's run (launch()): its intent defaults.
  a.frames = o.frames, a.interval = 1, a.warmup_s = o.warmup, a.measure_s = o.measure;
  a.wait_ms = 1000, a.depthcheck = 0, a.profile = o.profile;
  a.profile_off = o.profile_off;
  // A new picture queued by its distance in guest VBlanks (app.cpp vblank_spacing): without a
  // sound sink the guest is not paced by real time and runs ahead of the display, so a picture
  // the game drew 3 VBlanks after the last is ready for 2 refreshes; the cadence's fixed spacing
  // showed it a refresh early.
  // ASSUMPTION: with the ALSA sink pacing the guest the rule does no harm (Android's audio-paced
  // guest shows such a picture 3 refreshes after the last at the fixed spacing too); flips if a
  // Linux run with sound counts more late pictures than one without the rule.
  a.pace = 1;
  // The linked pairs earlier runs drew loaded before the guest starts (core::Start::preload,
  // fshader.h preload): on Panfrost each took tens of milliseconds of glProgramBinary on the
  // render thread in play, so loading them before the guest starts keeps that wait out of play.
  // Only a start with linked pairs (--lever without bit 5) preloads them: separable programs take
  // none of them.
  a.preload = separable(o.lever) ? 0 : 1;
  a.preload_reserve_mb = kPreloadReserveMb;
  a.audio = o.audio, a.audio_hw = o.audio_hw;  // default 16 frames (78 ms), cli.h
  a.stretch = o.stretch;
  a.image = o.image, a.save = o.save, a.input = o.input, a.fault = "";
  a.quiet_ms = 5000, a.skip = 4, a.counter_on = 0, a.place = o.place;
  a.lever = o.lever < 0 ? kShipLever : o.lever, a.native_res = o.native;
  a.smooth = o.smooth;
  a.shot = o.shot;
  a.state = o.state;
  a.gyro = 0, a.gyro_sens = 100, a.gyro_invert = 0;
  a.shared_save = "", a.game_romfs = "", a.language = o.language;
  a.stop_frame = 0, a.pica_stop_frame = o.pica_stop_frame;
  a.apk_romfs = "", a.source_dir = "", a.absolute_romfs = "", a.romfs = "";
  if (o.romfs[0] == '/') {
    a.absolute_romfs = o.romfs;  // the core checks its shape (core::absolute_romfs_ok)
  } else {
    a.romfs = o.romfs;
  }
  return a;
}

void screens(core::Start* a, const Options& o, const uint32_t panel_w[2], const uint32_t panel_h[2]) {
  const int widths[2] = {400, 320};
  for (int i = 0; i < 2; ++i) {
    const int w = int(panel_w[i]), h = int(panel_h[i]);
    const blit::Place p = i == 0 && (a->lever & (1 << 3)) != 0 ? blit::fill(w, h)
                                                               : blit::place(w, h, widths[i]);
    a->screen_w[i] = p.w, a->screen_h[i] = p.h;
    if (o.render[2 * i] > 0) a->screen_w[i] = o.render[2 * i], a->screen_h[i] = o.render[2 * i + 1];
  }
}

int mesa_cache(const char* files, const char* env, char* dir, size_t dir_size, char* note,
               size_t note_size) {
  if (env != nullptr && env[0] != '\0') return 0;
  const int n = snprintf(dir, dir_size, "%s/mesa-cache", files);
  struct stat st;
  if (n > 0 && size_t(n) < dir_size &&
      (mkdir(dir, 0755) == 0 || (errno == EEXIST && stat(dir, &st) == 0 && S_ISDIR(st.st_mode))))
    return 1;
  snprintf(note, note_size, "msr-linux: no Mesa shader cache: %s/mesa-cache cannot be created (%s)",
           files, n > 0 && size_t(n) >= dir_size ? "path too long" : strerror(errno));
  return 2;
}

}  // namespace cli
