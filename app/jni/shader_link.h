// The program list linked before play, without the platform: the rules (shader_prep.h) given
// the driver, the list and the links on EGL contexts. The platform names its EGL display and how
// a context is made; the rest - the stamp, the list from the RomFS, the jobs on
// shader_prep::kThreads workers, the log lines - is this one code on every platform.
//
// Each worker has its own EGL context, all in one share group with the first context. The
// programs themselves are not shared: each is saved as a binary into <files>/shader-cache (the
// directory the run hands fshader) and deleted, and the run's own context loads the binaries
// (fshader.h). The display is never terminated: the run's render thread takes the same
// process-wide EGLDisplay later.
#pragma once

#include <EGL/egl.h>
#include <stdint.h>

#include "shader_prep.h"

namespace shader_link {

// The platform's EGL. display(): the EGLDisplay the run will use (not yet initialised: prepare
// does it). context(): a GLES 3 context on `config` in `share`'s group. name: what context()
// makes, for the log ("GLES 3.2"). no_surface: where the display offers no pbuffer config, the
// contexts are made current on no surface (EGL_KHR_surfaceless_context,
// https://registry.khronos.org/EGL/extensions/KHR/EGL_KHR_surfaceless_context.txt, listed in
// docs/reference/SOURCES.md); false: a pbuffer config is required.
struct Egl {
  EGLDisplay (*display)();
  EGLContext (*context)(EGLDisplay display, EGLConfig config, EGLContext share);
  const char* name;
  bool no_surface;
};

struct Args {
  const char* files;        // the run's directory: the cache is <files>/shader-cache
  const char* romfs;        // the run's RomFS, "<path>:<offset>:<size>" (decimal or 0x hex)
  const char* vertex_path;  // the vertex program's path in the RomFS (starting with '/')
  int64_t version_code;  // the build's identity in the stamp (the APK's versionCode)
  Egl egl;
  // Whether the linked pairs are made too: each fragment program of the list with the vertex
  // program, then those of `seen` with its instanced variant, saved under the key a draw looks a
  // pair up by (fshader::prelink_pair). false: only the separable programs are linked.
  bool pairs;
  // The fragment programs whose instanced pairs are made, by GLSL hash, each once (no default
  // table: nullptr or nseen 0 is an unknown list, so every instanced pair is made). One that the
  // list does not hold also makes the table stale, and then every instanced pair is made.
  const uint64_t* seen = nullptr;
  uint32_t nseen = 0;
};

// Blocking: shader_prep::prepare with the device's driver, the list and the links, the cache
// directory checked first (private_dir.h: a refused one links nothing, kFailed); one log line
// with the outcome (app_log.h). `progress` is updated as it goes; `stop` may end it early.
shader_prep::Outcome prepare(const Args& a, shader_prep::Progress* progress,
                             const shader_prep::Stop* stop);

}  // namespace shader_link
