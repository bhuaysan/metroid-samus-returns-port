// msr-linux's first-start links (prelink.h): the parts without a device.
#include "prelink.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

namespace prelink {

bool romfs_spec(const char* files, const char* romfs, char* out, size_t out_size) {
  const int n = romfs[0] == '/' ? snprintf(out, out_size, "%s", romfs)
                                : snprintf(out, out_size, "%s/%s", files, romfs);
  return n > 0 && size_t(n) < out_size;
}

int64_t build_id(const char* path) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return 0;
  uint64_t h = 0xCBF29CE484222325u;  // FNV-1a 64
  uint8_t buf[1 << 16];
  ssize_t n;
  bool any = false;
  while ((n = read(fd, buf, sizeof buf)) > 0) {
    any = true;
    for (ssize_t i = 0; i < n; ++i) h = (h ^ buf[i]) * 0x100000001B3u;
  }
  close(fd);
  if (n < 0 || !any) return 0;
  const int64_t id = int64_t(h & 0x7FFFFFFFFFFFFFFFu);
  return id != 0 ? id : 1;
}

namespace {
constexpr char kHead[] = "Preparing the shaders for this handheld";
constexpr char kOnce[] =
    "This happens once, at the first start, and takes about half a minute.";
}  // namespace

void progress_text(uint32_t phase, uint32_t done, uint32_t total, int seconds, char* out,
                   size_t out_size) {
  if (phase == shader_prep::kLink && total > 0)
    snprintf(out, out_size, "%s\n\n%u of %u   (%d s)\n\n%s", kHead, done, total, seconds, kOnce);
  else
    snprintf(out, out_size, "%s\n\nReading the game's materials   (%d s)\n\n%s", kHead, seconds,
             kOnce);
}

void vertex_text(uint32_t done, uint32_t total, int seconds, char* out, size_t out_size) {
  snprintf(out, out_size, "%s\n\nVertex programs: %u of %u   (%d s)\n\n%s", kHead, done, total,
           seconds, kOnce);
}

void outcome_text(const shader_prep::Outcome& o, char* out, size_t out_size) {
  if (o.result == shader_prep::kCurrent || o.result == shader_prep::kComplete) {
    if (out_size > 0) out[0] = '\0';
    return;
  }
  snprintf(out, out_size,
           "Not every shader could be prepared ahead (%s): %s\n\nThe game starts now and prepares "
           "the rest while it plays, which can make it pause briefly. The next start tries again.",
           shader_prep::result_name(o.result), o.why[0] != '\0' ? o.why : "no reason given");
}

}  // namespace prelink
