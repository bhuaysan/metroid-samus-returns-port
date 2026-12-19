// kms::Ops over libdrm and libgbm (drm_ops.h): the device's connectors, CRTCs, framebuffers and
// page flips, and a gbm_surface per window in the EGL config's native format.
#include "drm_ops.h"

#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

namespace kms {

struct Device {
  int fd = -1;
  gbm_device* gbm = nullptr;
  int nconn = 0, ncrtc = 0;
  Connector conn[kMaxConnectors];
  drmModeModeInfo modes[kMaxConnectors][kMaxModes];  // the modes as the kernel gave them
  uint32_t crtc[kMaxCrtcs];
};

namespace {

// A buffer's framebuffer, kept as the buffer's user data and removed with it.
struct Fb {
  int fd;
  uint32_t id;
};
void fb_destroy(gbm_bo*, void* data) {
  Fb* f = static_cast<Fb*>(data);
  drmModeRmFB(f->fd, f->id);
  delete f;
}

void* surface_create(void* ctx, uint32_t w, uint32_t h, uint32_t format) {
  Device* d = static_cast<Device*>(ctx);
  return gbm_surface_create(d->gbm, w, h, format, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
}
void surface_destroy(void*, void* s) { gbm_surface_destroy(static_cast<gbm_surface*>(s)); }
void* lock_front(void*, void* s) {
  return gbm_surface_lock_front_buffer(static_cast<gbm_surface*>(s));
}
void release(void*, void* s, void* bo) {
  gbm_surface_release_buffer(static_cast<gbm_surface*>(s), static_cast<gbm_bo*>(bo));
}
int framebuffer(void* ctx, void* p, uint32_t* fb) {
  Device* d = static_cast<Device*>(ctx);
  gbm_bo* bo = static_cast<gbm_bo*>(p);
  if (Fb* f = static_cast<Fb*>(gbm_bo_get_user_data(bo)); f != nullptr) {
    *fb = f->id;
    return 0;
  }
  const uint32_t handles[4] = {gbm_bo_get_handle(bo).u32, 0, 0, 0};
  const uint32_t pitches[4] = {gbm_bo_get_stride(bo), 0, 0, 0};
  const uint32_t offsets[4] = {0, 0, 0, 0};
  uint32_t id = 0;
  if (drmModeAddFB2(d->fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo), gbm_bo_get_format(bo),
                    handles, pitches, offsets, &id, 0) != 0)
    return -errno;
  gbm_bo_set_user_data(bo, new Fb{d->fd, id}, fb_destroy);
  *fb = id;
  return 0;
}
int set_crtc(void* ctx, const Panel& p, uint32_t fb) {
  Device* d = static_cast<Device*>(ctx);
  uint32_t conn = p.connector_id;
  return drmModeSetCrtc(d->fd, p.crtc_id, fb, 0, 0, &conn, 1, &d->modes[p.connector][p.mode]) == 0
             ? 0
             : -errno;
}
int page_flip(void* ctx, uint32_t crtc_id, uint32_t fb, void* data) {
  Device* d = static_cast<Device*>(ctx);
  return drmModePageFlip(d->fd, crtc_id, fb, DRM_MODE_PAGE_FLIP_EVENT, data) == 0 ? 0 : -errno;
}
// The page-flip handler: the flip's vblank sequence and time, the panel by its data.
void on_flip(int, unsigned sequence, unsigned tv_sec, unsigned tv_usec, void* data) {
  Screens::flipped(data, tv_sec, tv_usec, sequence);
}
int wait_event(void* ctx, int timeout_ms) {
  Device* d = static_cast<Device*>(ctx);
  pollfd p = {d->fd, POLLIN, 0};
  int r;
  do r = poll(&p, 1, timeout_ms);
  while (r < 0 && errno == EINTR);
  if (r < 0) return -errno;
  if (r == 0) return 0;
  drmEventContext ev = {};
  ev.version = 2;
  ev.page_flip_handler = on_flip;
  return drmHandleEvent(d->fd, &ev) == 0 ? 1 : -EIO;
}
// Whether the device's event times use CLOCK_MONOTONIC (DRM_CAP_TIMESTAMP_MONOTONIC).
int timestamp_monotonic(void* ctx) {
  Device* d = static_cast<Device*>(ctx);
  uint64_t v = 0;
  if (drmGetCap(d->fd, DRM_CAP_TIMESTAMP_MONOTONIC, &v) != 0) return -errno;
  return v == 1 ? 1 : 0;
}
int64_t now(void*) {
  timespec t = {};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
void sleep_until(void*, int64_t ns) {
  const timespec t = {time_t(ns / 1000000000), long(ns % 1000000000)};
  while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) {
  }
}

}  // namespace

Device* device_open(const char* path, char* err, size_t err_size) {
  Device* d = new Device();
  d->fd = ::open(path, O_RDWR | O_CLOEXEC);
  if (d->fd < 0) {
    snprintf(err, err_size, "kms: cannot open %s: %s", path, strerror(errno));
    delete d;
    return nullptr;
  }
  drmModeRes* res = drmModeGetResources(d->fd);
  if (res == nullptr) {
    snprintf(err, err_size, "kms: %s has no KMS resources: %s", path, strerror(errno));
    device_close(d);
    return nullptr;
  }
  d->ncrtc = res->count_crtcs < kMaxCrtcs ? res->count_crtcs : kMaxCrtcs;
  for (int k = 0; k < d->ncrtc; ++k) d->crtc[k] = res->crtcs[k];
  for (int k = 0; k < res->count_connectors && d->nconn < kMaxConnectors; ++k) {
    drmModeConnector* c = drmModeGetConnector(d->fd, res->connectors[k]);
    if (c == nullptr) continue;
    Connector& o = d->conn[d->nconn];
    o = Connector();
    o.id = c->connector_id;
    const char* type = drmModeGetConnectorTypeName(c->connector_type);
    snprintf(o.name, sizeof o.name, "%s-%u", type != nullptr ? type : "Unknown",
             c->connector_type_id);
    o.connected = c->connection == DRM_MODE_CONNECTED;
    o.modes = c->count_modes < kMaxModes ? c->count_modes : kMaxModes;
    for (int m = 0; m < o.modes; ++m) {
      d->modes[d->nconn][m] = c->modes[m];
      const drmModeModeInfo& mi = c->modes[m];
      o.mode[m] = Mode{mi.hdisplay, mi.vdisplay, mi.vrefresh,
                       (mi.type & DRM_MODE_TYPE_PREFERRED) != 0, mi.clock, mi.htotal, mi.vtotal};
    }
    o.current_crtc = -1;
    for (int e = 0; e < c->count_encoders; ++e) {
      drmModeEncoder* enc = drmModeGetEncoder(d->fd, c->encoders[e]);
      if (enc == nullptr) continue;
      o.possible_crtcs |= enc->possible_crtcs;
      if (enc->encoder_id == c->encoder_id)
        for (int j = 0; j < d->ncrtc; ++j)
          if (enc->crtc_id != 0 && d->crtc[j] == enc->crtc_id) o.current_crtc = j;
      drmModeFreeEncoder(enc);
    }
    drmModeFreeConnector(c);
    ++d->nconn;
  }
  drmModeFreeResources(res);
  d->gbm = gbm_create_device(d->fd);
  if (d->gbm == nullptr) {
    snprintf(err, err_size, "kms: no GBM device on %s: %s", path, strerror(errno));
    device_close(d);
    return nullptr;
  }
  return d;
}

void device_close(Device* d) {
  if (d == nullptr) return;
  if (d->gbm != nullptr) gbm_device_destroy(d->gbm);
  if (d->fd >= 0) close(d->fd);
  delete d;
}

const Connector* connectors(const Device* d, int* n) {
  *n = d->nconn;
  return d->conn;
}
const uint32_t* crtcs(const Device* d, int* n) {
  *n = d->ncrtc;
  return d->crtc;
}
void* gbm(Device* d) { return d->gbm; }
Ops ops(Device* d) {
  return Ops{d,          surface_create, surface_destroy,     lock_front, release,
             framebuffer, set_crtc,       page_flip,           wait_event, timestamp_monotonic,
             now,         sleep_until};
}

bool dumb_create(Device* d, uint32_t w, uint32_t h, Dumb* b, char* err, size_t err_size) {
  *b = Dumb();
  drm_mode_create_dumb c = {};
  c.width = w, c.height = h, c.bpp = 32;  // color mode 32: DRM_FORMAT_XRGB8888
  if (drmIoctl(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) != 0) {
    snprintf(err, err_size, "kms: no %ux%u dumb buffer (%s)", w, h, strerror(errno));
    return false;
  }
  b->handle = c.handle, b->pitch = c.pitch, b->size = c.size;
  if (drmModeAddFB(d->fd, w, h, 24, 32, c.pitch, c.handle, &b->fb) != 0) {
    snprintf(err, err_size, "kms: no framebuffer for a dumb buffer (%s)", strerror(errno));
    b->fb = 0;
    dumb_destroy(d, b);
    return false;
  }
  drm_mode_map_dumb m = {};
  m.handle = c.handle;
  void* p = MAP_FAILED;
  if (drmIoctl(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &m) == 0)
    p = mmap(nullptr, size_t(c.size), PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, off_t(m.offset));
  if (p == MAP_FAILED) {
    snprintf(err, err_size, "kms: a dumb buffer cannot be mapped (%s)", strerror(errno));
    dumb_destroy(d, b);
    return false;
  }
  b->px = static_cast<uint32_t*>(p);
  return true;
}

int dumb_show(Device* d, const Panel& p, const Dumb& b) { return set_crtc(d, p, b.fb); }

void dumb_destroy(Device* d, Dumb* b) {
  if (b->px != nullptr) munmap(b->px, size_t(b->size));
  if (b->fb != 0) drmModeRmFB(d->fd, b->fb);
  if (b->handle != 0) {
    drm_mode_destroy_dumb x = {};
    x.handle = b->handle;
    drmIoctl(d->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &x);
  }
  *b = Dumb();
}

}  // namespace kms
