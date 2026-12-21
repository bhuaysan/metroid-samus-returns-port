// msr-linux's DRM device: the DRM node opened, its connectors and CRTCs listed for kms::choose,
// a GBM device on it for EGL, and kms::Ops over libdrm and libgbm. Built only for the device
// (the host tests drive kms.cpp over a fake).
#ifndef APP_LINUX_DRM_OPS_H
#define APP_LINUX_DRM_OPS_H

#include <stddef.h>

#include "kms.h"

namespace kms {

struct Device;

// Opens `path` (/dev/dri/card0), its KMS resources and a GBM device on it; null with `err` naming
// what failed.
Device* device_open(const char* path, char* err, size_t err_size);
void device_close(Device* d);

const Connector* connectors(const Device* d, int* n);
const uint32_t* crtcs(const Device* d, int* n);
// The gbm_device, the native display of EGL_PLATFORM_GBM_KHR.
void* gbm(Device* d);
Ops ops(Device* d);

// A buffer the CPU draws into and a panel scans out (message.h): a dumb buffer of w x h at 32 bits
// a pixel, XRGB8888, its framebuffer and its mapping. `px` holds pitch / 4 pixels a row.
struct Dumb {
  uint32_t handle = 0, fb = 0, pitch = 0;
  uint64_t size = 0;
  uint32_t* px = nullptr;
};
// Makes it: false with `err` naming the step that failed (nothing is left made).
bool dumb_create(Device* d, uint32_t w, uint32_t h, Dumb* b, char* err, size_t err_size);
// Scans it out on the panel by a mode set: 0 or a negative errno.
int dumb_show(Device* d, const Panel& p, const Dumb& b);
// Unmaps it, removes its framebuffer (a panel showing it goes off) and frees it.
void dumb_destroy(Device* d, Dumb* b);

}  // namespace kms

#endif  // APP_LINUX_DRM_OPS_H
