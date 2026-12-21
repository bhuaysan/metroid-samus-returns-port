// msr-linux's platform functions (app_core.h) but egl_display, which main.cpp keeps with the
// DRM device: the two windows on the panels' GBM surfaces, the presents by page flip and the
// display's clock from the flips' events (kms.h, "The display clock"). Apart from main.cpp so that
// the host tests run them over a fake device (tests/app/t_linux_clock.cpp).
#ifndef APP_LINUX_PLATFORM_LINUX_H
#define APP_LINUX_PLATFORM_LINUX_H

#include "kms.h"

namespace linux_platform {

// The panels' screens over `ops`, both windows there, held flips as `flip` (kms::Screens::open):
// before core::start.
void open(const kms::Ops& ops, const kms::Panel panels[2], int flip = kms::Screens::kFlipPaired);
// core::resume's attach (app_core.h): both panels are there again to make surfaces on, after a
// core::pause released them (the lid, main.cpp). The screens make a new GBM surface each and set
// the mode again at its first present (kms::Screens::release, surface).
void attach(void* ctx);
// The screens, for the tests.
kms::Screens& screens();

}  // namespace linux_platform

#endif  // APP_LINUX_PLATFORM_LINUX_H
