// msr-linux's stand-ins for the gyro, a platform service with its own seam (app_core.h):
// ASSUMPTION: the RG DS Plus has no motion sensor; flips if a device reports gyroscope events and
// the run must use them. The thread is never started and the run has gyro 0; these answer the
// calls the core still makes with no turn. The input is the portable input half's
// (app/jni/input_core.cpp) fed by evdev.cpp; the sound is audio_alsa.cpp's.
#include "motion_core.h"

void motion_start(const motion::Config&) {}
void motion_pause() {}
void motion_resume() {}
void motion_stop() {}
