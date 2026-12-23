// msr-linux's command line on the host (app/linux/cli.cpp): the options, their defaults (the
// connectors DSI-2 top and DSI-1 bottom, the ship layout's -1s), each refusal by name, and the
// core's Start it makes - a player's run with sound and without gyro, a RomFS by absolute path as the
// absolute RomFS seam (app_core.h absolute_romfs_ok), a RomFS name as a file in --files. Usage: t_linux_cli; prints "PASS linux_cli" last.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

#include <initializer_list>

#include "cli.h"
#include "evdev.h"
#include "message.h"

namespace {
int g_fail = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++g_fail;
  }
}
int parse(std::initializer_list<const char*> args, cli::Options* o, char* err, size_t n) {
  char* argv[48];
  int argc = 0;
  argv[argc++] = const_cast<char*>("msr-linux");
  for (const char* a : args) argv[argc++] = const_cast<char*>(a);
  err[0] = '\0';
  return cli::parse(argc, argv, o, err, n);
}
}  // namespace

int main() {
  cli::Options o;
  char err[256];
  // The device's start command with the defaults.
  check(parse({"--files", "/tmp/msr", "--image", "code.elf", "--romfs",
               "/data/roms/samus.cci:3135488:470877168"}, &o, err, sizeof err) == 0,
        "the start command parses");
  check(strcmp(o.top, "DSI-2") == 0 && strcmp(o.bottom, "DSI-1") == 0,
        "top DSI-2, bottom DSI-1 by default");
  check(strcmp(o.card, "/dev/dri/card0") == 0, "card0 by default");
  check(strcmp(o.libs, "/tmp/msr") == 0, "the guest in --files by default");
  check(o.frames == 0 && o.lever == -1 && o.native == -1 && o.place == 3 && o.flip == 2 &&
            strcmp(o.save, "save") == 0 && strcmp(o.language, "") == 0,
        "the player's defaults");
  core::Start a = cli::start(o);
  check(strcmp(a.absolute_romfs, "/data/roms/samus.cci:3135488:470877168") == 0 &&
            strcmp(a.romfs, "") == 0 && a.apk_romfs[0] == '\0' && a.source_dir[0] == '\0',
        "an absolute RomFS goes on the neutral absolute seam, the packaged fields empty");
  check(core::absolute_romfs_ok(a.absolute_romfs), "the core's own check takes it");
  check(!core::absolute_romfs_ok("relative.cci:0:1") &&
            !core::absolute_romfs_ok("/a.cci:0:0") && !core::absolute_romfs_ok("/a.cci:x:1") &&
            !core::absolute_romfs_ok("/a.cci:0:1:2") && !core::absolute_romfs_ok("/a.cci:0"),
        "the absolute RomFS check refuses a relative path, zero size, a non-decimal number and a "
        "wrong field count");
  check(strcmp(a.files, "/tmp/msr") == 0 && strcmp(a.libs, "/tmp/msr") == 0 &&
            strcmp(a.image, "code.elf") == 0 && strcmp(a.save, "save") == 0,
        "files, libs, image and save as given");
  check(a.audio == 1 && a.audio_hw == 16 && o.audio_buffer_ms == 40 &&
            strcmp(o.audio_device, "default") == 0 && strcmp(o.pan_debug, "-") == 0,
        "a player's run with sound on the system's ALSA output (\"default\"), high-water 16, 40 ms");
  check(a.stretch == 1, "a player's run stretches a slow guest's sound");
  check(a.gyro == 0 && a.measure_s == 0 && a.profile == 0 && a.input[0] == '\0' &&
            a.state[0] == '\0' && a.shared_save[0] == '\0' && a.game_romfs[0] == '\0',
        "a player's run without gyro, measurement, script, state or shared folder");
  check(a.lever == 56 && cli::kShipLever == 56 && a.native_res == -1 && a.frames == 0 &&
            a.quiet_ms == 5000 && a.skip == 4 && a.wait_ms == 1000 && a.interval == 1 &&
            a.place == 3,
        "the ship layout with separable programs (lever 56), 2x by the core, no frame limit");
  check(a.preload == 0 && cli::separable(-1) && cli::separable(56) && !cli::separable(24) &&
            !cli::separable(0),
        "a start with separable programs preloads no linked pairs");
  // Every option.
  check(parse({"--files", "/f", "--libs", "/l", "--image", "c.elf", "--romfs", "r.bin:0:9",
               "--save", "s2", "--card", "/dev/dri/card1", "--top", "card0-HDMI-A-1", "--bottom",
               "DSI-3", "--frames", "60", "--language", "de", "--lever", "0", "--native", "1",
               "--place", "0", "--flip", "0", "--audio", "0", "--audio-device", "plughw:0"}, &o,
              err, sizeof err) == 0,
        "every option parses");
  check(o.audio == 0 && strcmp(o.audio_device, "plughw:0") == 0 &&
            cli::start(o).audio == 0,
        "--audio 0 and --audio-device kept, a run without sound passed on");
  check(strcmp(o.libs, "/l") == 0 && strcmp(o.card, "/dev/dri/card1") == 0 &&
            strcmp(o.top, "card0-HDMI-A-1") == 0 && strcmp(o.bottom, "DSI-3") == 0 &&
            o.frames == 60 && o.lever == 0 && o.native == 1 && o.place == 0 && o.flip == 0 &&
            strcmp(o.language, "de") == 0 && strcmp(o.save, "s2") == 0,
        "every option's value kept");
  a = cli::start(o);
  check(strcmp(a.romfs, "r.bin:0:9") == 0 && a.absolute_romfs[0] == '\0' &&
            a.apk_romfs[0] == '\0' && a.source_dir[0] == '\0',
        "a RomFS name goes as a file in --files");
  check(a.frames == 60 && a.lever == 0 && a.native_res == 1 && a.place == 0 &&
            strcmp(a.language, "de") == 0,
        "the numbers and the language passed on");
  // The refusals.
  check(parse({"--help"}, &o, err, sizeof err) == 1, "--help");
  check(parse({"--image", "c", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --files is missing") == 0,
        "no --files named");
  check(parse({"--files", "/f", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --image is missing") == 0,
        "no --image named");
  check(parse({"--files", "/f", "--image", "c"}, &o, err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --romfs is missing") == 0,
        "no --romfs named");
  check(parse({"--files", "rel", "--image", "c", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --files rel is not an absolute path") == 0,
        "a relative --files refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--frames"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --frames needs a value") == 0,
        "an option without its value");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--frames", "-1"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --frames -1 is not a number from 0 to 999999999") == 0,
        "a negative frame count refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--lever", "8x"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --lever 8x is not a number from -1 to 999999999") == 0,
        "a lever that is no number refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--profile", "3"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --profile 3 is not a number from 0 to 2") == 0,
        "a profile beyond 2 refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--flip", "2"}, &o, err,
              sizeof err) == 0 && o.flip == 2,
        "flip mode 2 (the flip thread) taken");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--pan-debug", "noafbc"}, &o,
              err, sizeof err) == 0 && strcmp(o.pan_debug, "noafbc") == 0,
        "--pan-debug noafbc taken");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--flip", "3"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --flip 3 is not a number from 0 to 2") == 0,
        "a flip mode beyond 2 refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--audio-hw", "24",
               "--audio-buffer", "80"}, &o, err, sizeof err) == 0 &&
            o.audio_buffer_ms == 80 && cli::start(o).audio_hw == 24,
        "--audio-hw passed to the core, --audio-buffer kept");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--audio-hw", "33"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --audio-hw 33 is not a number from 1 to 32") == 0,
        "a high-water mark beyond the ring refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--audio-buffer", "5"}, &o,
              err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --audio-buffer 5 is not a number from 10 to 500") == 0,
        "a buffer below 10 ms refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--audio", "2"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --audio 2 is not a number from 0 to 1") == 0,
        "an audio switch beyond 1 refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--stretch", "0"}, &o, err,
              sizeof err) == 0 &&
            o.stretch == 0 && cli::start(o).stretch == 0,
        "--stretch 0 passed to the core");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--stretch", "2"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --stretch 2 is not a number from 0 to 1") == 0,
        "--stretch outside 0 and 1 refused");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--measure", "-5"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: --measure -5 is not a number from 0 to 999999999") == 0,
        "a negative window refused");
  // A scripted run with its profile and measure window.
  check(parse({"--files", "/f", "--image", "c.elf", "--romfs", "r.bin:0:9", "--input",
               "scene.input", "--frames", "3100", "--profile", "1", "--warmup", "13",
               "--measure", "38"}, &o, err, sizeof err) == 0,
        "a scripted run's options parse");
  a = cli::start(o);
  check(strcmp(a.input, "scene.input") == 0 && a.frames == 3100 && a.profile == 1 &&
            a.warmup_s == 13 && a.measure_s == 38 && a.interval == 1,
        "the scene's script, profile and window passed on");
  check(a.pace == 1, "msr-linux queues a new picture by its distance in guest VBlanks (pace 1)");
  check(a.preload == 0, "a scripted run without --lever preloads no linked pairs either");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--lever", "24"}, &o, err,
              sizeof err) == 0,
        "--lever 24 parses");
  a = cli::start(o);
  check(a.lever == 24 && a.preload == 1,
        "with linked pairs (--lever 24) the pairs earlier runs drew are preloaded (preload 1)");
  check(a.preload_reserve_mb == 400 && cli::kPreloadReserveMb == 400,
        "msr-linux's preload leaves 400 MB of MemAvailable");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--preload", "0"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: unknown option --preload") == 0,
        "no --preload switch left");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--pace", "0"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: unknown option --pace") == 0,
        "no --pace switch left");
  check(a.profile_off == core::kProfileOffGpuTimer,
        "a profiled run leaves the GPU timer queries out by default");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--profile", "1",
               "--profile-off", "5"}, &o, err, sizeof err) == 0,
        "--profile-off parses");
  a = cli::start(o);
  check(a.profile == 1 && a.profile_off == 5, "the profile's parts left out passed on");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--profile", "1",
               "--profile-off", "0"}, &o, err, sizeof err) == 0 &&
            cli::start(o).profile_off == 0,
        "--profile-off 0 gives the whole profile, the GPU timer queries too");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--profile-off", "32"}, &o,
              err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --profile-off 32 is not a number from 0 to 31") == 0,
        "a --profile-off mask with an unknown part refused");
  {
    // --native 1's sizes on the RG DS Plus's 1024x768 panels: with the ship lever both screens
    // on the whole panel, without the panel bit the top at the largest 5:3 place.
    const uint32_t w[2] = {1024, 1024}, h[2] = {768, 768};
    core::Start s = {};
    s.lever = cli::kShipLever;
    cli::screens(&s, cli::Options(), w, h);
    check(s.screen_w[0] == 1024 && s.screen_h[0] == 768 && s.screen_w[1] == 1024 && s.screen_h[1] == 768,
          "with the ship lever both screens are the whole 1024x768 panel");
    s.lever = 0;
    cli::screens(&s, cli::Options(), w, h);
    check(s.screen_w[0] == 1024 && s.screen_h[0] == 614 && s.screen_w[1] == 1024 && s.screen_h[1] == 768,
          "without the panel bit the top is 1024x614");
    check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--native", "1", "--render",
                 "1024x576:640x480"}, &o, err, sizeof err) == 0, "--render parses");
    cli::screens(&s, o, w, h);
    check(s.screen_w[0] == 1024 && s.screen_h[0] == 576 && s.screen_w[1] == 640 && s.screen_h[1] == 480,
          "--render's sizes replace the panels'");
    check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--render", "1024x576"}, &o,
                err, sizeof err) == 2 &&
              strcmp(err, "msr-linux: --render 1024x576 is not TWxTH:BWxBH with sizes from 240 to 2048") == 0,
          "a --render without the bottom's size refused");
  }
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--shot", "6000"}, &o, err,
              sizeof err) == 0 && o.shot == 6000,
        "--shot parses");
  check(cli::start(o).shot == 6000, "--shot is the core's shot frame");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 0 &&
            cli::start(o).shot == 0,
        "no shot by default");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--pica-stop-frame", "900"}, &o,
              err, sizeof err) == 0 &&
            cli::start(o).pica_stop_frame == 900,
        "--pica-stop-frame is the core's pica_stop_frame");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 0 &&
            cli::start(o).pica_stop_frame == 0,
        "no forced draw stop by default");
  // --state: a start from a savestate; its HID record has no script, so not with --input.
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--state", "slot1"}, &o, err,
              sizeof err) == 0 &&
            strcmp(cli::start(o).state, "slot1") == 0,
        "--state is the core's state");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 0 &&
            strcmp(cli::start(o).state, "") == 0,
        "a start from the boot by default");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--state", "slot1", "--input",
               "a.input"}, &o, err, sizeof err) == 2 &&
            strcmp(err, "msr-linux: --state and --input exclude each other: the state holds no "
                        "input script") == 0,
        "--state with --input refused");
  check(strstr(cli::usage(), "--measure S") != nullptr && strstr(cli::usage(), "--input NAME") != nullptr,
        "the usage names the measurement options");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--fullscreen", "1"}, &o, err,
              sizeof err) == 2 &&
            strcmp(err, "msr-linux: unknown option --fullscreen") == 0,
        "an unknown option refused");
  check(strstr(cli::usage(), "--top NAME") != nullptr && strstr(cli::usage(), "DSI-2") != nullptr,
        "the usage names the connector options");
  // The input: the bottom touchscreen's path, the event log, the self-check.
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1"}, &o, err, sizeof err) == 0 &&
            strcmp(o.touch, "fe5e0000.i2c") == 0 && o.input_log == 0 && o.input_check == 0,
        "the bottom touchscreen at fe5e0000.i2c by default, no event log, no check");
  check(parse({"--input-check", "10"}, &o, err, sizeof err) == 0 && o.input_check == 10,
        "--input-check needs no run's options");
  check(parse({"--input-check", "0"}, &o, err, sizeof err) == 2 &&
            strstr(err, "--files is missing") != nullptr,
        "--input-check 0 is a run, which needs --files");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--input-log", "2"}, &o, err,
              sizeof err) == 2 &&
            strstr(err, "--input-log 2 is not a number from 0 to 1") != nullptr,
        "--input-log 2 refused by name");
  check(parse({"--files", "/f", "--image", "c", "--romfs", "/r:0:1", "--touch", "fe5c0000.i2c",
               "--input-log", "1"}, &o, err, sizeof err) == 0 &&
            strcmp(o.touch, "fe5c0000.i2c") == 0 && o.input_log == 1,
        "--touch and --input-log taken");
  // --message: no run's options needed, the keys checked; the answers.
  check(parse({"--message", "Hello"}, &o, err, sizeof err) == 0 && strcmp(o.message, "Hello") == 0 &&
            strcmp(o.message_keys, "a") == 0 && o.message_bottom == nullptr &&
            o.message_timeout == 600,
        "--message needs no run's options; keys a, 600 s by default");
  check(parse({"--message", "Q", "--message-keys", "a,y", "--message-bottom", "A keep",
               "--message-timeout", "0"}, &o, err, sizeof err) == 0 &&
            strcmp(o.message_keys, "a,y") == 0 && strcmp(o.message_bottom, "A keep") == 0 &&
            o.message_timeout == 0,
        "--message-keys, --message-bottom and --message-timeout taken");
  check(parse({"--message", "Q", "--message-keys", "a,z"}, &o, err, sizeof err) == 2 &&
            strstr(err, "--message-keys a,z names an unknown key") != nullptr,
        "an unknown key refused by name");
  {
    uint32_t m = 0;
    check(message::parse_keys("a,y", &m) && m == ((1u << 0) | (1u << 11)) &&
              message::parse_keys("any", &m) && m == 0xFFFu && !message::parse_keys("", &m) &&
              !message::parse_keys("a,", &m) && !message::parse_keys("ay", &m),
          "parse_keys: a,y; any; an empty list, a trailing comma and an unknown name refused");
    char t[80];
    message::keys_text((1u << 0) | (1u << 11), t, sizeof t);
    check(strcmp(t, "Press A or Y") == 0, "keys_text: Press A or Y");
    message::keys_text((1u << 0) | (1u << 1) | (1u << 11), t, sizeof t);
    check(strcmp(t, "Press A, B or Y") == 0, "keys_text: Press A, B or Y");
    message::keys_text(0xFFFu, t, sizeof t);
    check(strcmp(t, "Press any key") == 0, "keys_text: any");
    input_event e = {};
    // The PAD bits as evdev::pad_bit gives them (A bit 0, B bit 1, Y bit 11; t_linux_evdev).
    const uint32_t a = 1u << 0, b = 1u << 1, y = 1u << 11, ay = a | y;
    e.type = EV_KEY, e.code = BTN_EAST, e.value = 1;
    check(message::answer(evdev::kJoypad, e, a, ay) == a && strcmp(message::key_name(a), "a") == 0,
          "a press of A answers a");
    e.value = 0;
    check(message::answer(evdev::kJoypad, e, a, ay) == 0, "a release answers nothing");
    e.value = 2;
    check(message::answer(evdev::kJoypad, e, a, ay) == 0, "a repeat answers nothing");
    e.value = 1;
    check(message::answer(evdev::kJoypad, e, b, ay) == 0 &&
              message::answer(evdev::kJoypad, e, 0, ay) == 0,
          "a key not asked for, or with no 3DS button, answers nothing");
    check(message::answer(evdev::kJoypad, e, y, ay) == y && strcmp(message::key_name(y), "y") == 0,
          "Y answers y");
    check(message::answer(evdev::kHome, e, 0, ay) == message::kHome &&
              strcmp(message::key_name(message::kHome), "home") == 0 &&
              strcmp(message::key_name(0), "none") == 0,
          "the home key always answers home");
    check(message::answer(evdev::kTouch, e, a, 0xFFFu) == 0 &&
              message::answer(evdev::kLid, e, a, 0xFFFu) == 0,
          "the touchscreen and the lid answer nothing");
    e.type = EV_ABS;
    check(message::answer(evdev::kJoypad, e, a, ay) == 0, "only key events answer");
  }
  // Mesa's shader cache: default <files>/mesa-cache, created; a set environment wins;
  // an uncreatable directory is one line and no cache.
  {
    char base[] = "/tmp/t_linux_cli_XXXXXX";
    check(mkdtemp(base) != nullptr, "a scratch directory");
    char dir[256], note[512], want[300];
    snprintf(want, sizeof want, "%s/mesa-cache", base);
    check(cli::mesa_cache(base, nullptr, dir, sizeof dir, note, sizeof note) == 1 &&
              strcmp(dir, want) == 0 && access(want, W_OK) == 0,
          "MESA_SHADER_CACHE_DIR unset: <files>/mesa-cache, created");
    check(cli::mesa_cache(base, "", dir, sizeof dir, note, sizeof note) == 1 &&
              cli::mesa_cache(base, nullptr, dir, sizeof dir, note, sizeof note) == 1,
          "an empty value counts as unset; an existing directory is taken");
    dir[0] = '\0';
    check(cli::mesa_cache(base, "/elsewhere", dir, sizeof dir, note, sizeof note) == 0 &&
              dir[0] == '\0',
          "a set MESA_SHADER_CACHE_DIR wins, nothing created");
    char file[300];
    snprintf(file, sizeof file, "%s/afile", base);
    FILE* f = fopen(file, "w");
    if (f != nullptr) fclose(f);
    check(cli::mesa_cache(file, nullptr, dir, sizeof dir, note, sizeof note) == 2 &&
              strstr(note, "no Mesa shader cache") != nullptr && strstr(note, "afile/mesa-cache") != nullptr &&
              strchr(note, '\n') == nullptr,
          "a directory that cannot be created: one line naming it");
    check(cli::mesa_cache("/nonexistent-msr", nullptr, dir, sizeof dir, note, sizeof note) == 2,
          "a missing --files: failure, not a crash");
    rmdir(want);
    unlink(file);
    rmdir(base);
  }
  if (g_fail != 0) {
    printf("FAIL linux_cli: %d checks\n", g_fail);
    return 1;
  }
  printf("PASS linux_cli\n");
  return 0;
}
