// msr-linux's first start links the program list before play: the linking is Android's
// (app/jni/shader_link.h, the rules in shader_prep.h), on the GBM display the run will draw on;
// its progress is text on the panels by dumb buffers (message.h Board), before the run's KMS and
// GBM surfaces exist.
//
// The panels: the text is on the panels only while no EGL surface is (the run's surfaces are made
// after run() returns, by linux_platform), so the four linking contexts and the text never share
// a panel: the contexts have no window surface (a pbuffer or none), the text is CPU-drawn into
// dumb buffers set by one mode set, and closing the board removes their framebuffers, which turns
// the panels off until the run's first present sets its own mode - as after msr-linux --message.
//
// What is pure here (the RomFS path, the build's identity, the texts) is tested on the host by
// tests/app/t_linux_prelink.cpp; run() is the device's (prelink_run.cpp).
#ifndef APP_LINUX_PRELINK_H
#define APP_LINUX_PRELINK_H

#include <stddef.h>
#include <stdint.h>

#include <atomic>

#include "kms.h"
#include "shader_prep.h"

namespace kms {
struct Device;
}

namespace prelink {

// The RomFS spec of the run as shader_link takes it ("<path>:<offset>:<size>"): `romfs` as the
// command line gives it (cli.h: an absolute file, or a name in `files`). False when it does not
// fit.
bool romfs_spec(const char* files, const char* romfs, char* out, size_t out_size);

// The stamp's build identity (shader_prep.h's versionCode on Android, where the APK's versionCode
// changes with every release): the FNV-1a 64 of the file at `path` - msr-linux's own,
// /proc/self/exe - with the top bit cleared, so every other build links the list again (its GLSL
// may differ; the binaries' keys hold the GLSL's hash, a stamp does not). 0 when the file cannot
// be read (a hash of 0 is returned as 1): run() then links nothing ahead and says so, since a
// stamp without the build's identity could match the next build.
int64_t build_id(const char* path);

// The top panel's text while the list is made or linked: `phase` shader_prep::Phase, `done` of
// `total` jobs, `seconds` since the start.
void progress_text(uint32_t phase, uint32_t done, uint32_t total, int seconds, char* out,
                   size_t out_size);
// The top panel's text while the vertex programs of vertex.keys are loaded ahead (run(): `done` of
// `total`, `seconds` since that began).
void vertex_text(uint32_t done, uint32_t total, int seconds, char* out, size_t out_size);
// The top panel's text when the outcome is neither current nor complete (the run starts anyway):
// the reason and what it means for the play. Empty for current and complete.
void outcome_text(const shader_prep::Outcome& o, char* out, size_t out_size);

// Links the list for the run of `files` (its RomFS `romfs` as given, its code.elf `image` in
// `files`) unless the stamp says it is current; shows the progress on `panels` from the moment
// the list is made and the reason for ~5 s when the outcome is not whole. A `signal` that turns
// non-zero stops it before its next link (no stamp). Never stops the run: whatever it returns,
// the caller starts the run (a program not linked here links in play). Blocking.
// Then the vertex programs earlier runs' draws took (<files>/shader-cache/vertex.keys, app.cpp
// PreloadList) are each loaded once from their binaries, on threads of their own, and each pays
// here what Mesa on Panfrost otherwise makes the play pay with its own shader cache
// (<files>/mesa-cache) cold: the first texture upload after a draw with the program compiles the
// AFBC staging blit. So each program is drawn with once - in a pipeline with a fragment program
// of fragment.keys, the one a run first drew it with - and one texture is uploaded after it. In
// play that was a freeze; here it is a wait behind the progress text, which is shown only once
// the loads take longer than about a second.
// ASSUMPTION: what Mesa compiles there depends on the vertex program only, not on the fragment
// program or the texture's size; flips if a TEXMISS line of seconds shows up in a run whose
// vertex programs were all "loaded and drawn ahead".
// A program drawn ahead is named in <Mesa's cache>/msr-vertex.done and left out by the next
// starts, which then make no context here.
shader_prep::Outcome run(kms::Device* device, const kms::Panel panels[2], const char* files,
                         const char* romfs, const char* image, const std::atomic<int>* signal);

}  // namespace prelink

#endif  // APP_LINUX_PRELINK_H
