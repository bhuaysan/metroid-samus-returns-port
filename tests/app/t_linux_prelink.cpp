// msr-linux's first-start links on the host (app/linux/prelink.cpp): the
// RomFS spec shader_link gets (an absolute file as given, a name in the files directory), the
// stamp's build identity (the FNV-1a 64 of msr-linux's own file: another file another
// identity, the same file the same; never 0 for a readable file; 0 for none), and the panels'
// texts (the progress with done of total, the reading before it; the reason when the list is not
// whole, none when current or complete).
// Usage: t_linux_prelink <scratch dir>; prints "PASS linux_prelink" last.
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "prelink.h"

namespace {
int g_fail = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++g_fail;
  }
}
void put(const char* path, const char* text) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0) (void)!write(fd, text, strlen(text)), close(fd);
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return printf("usage: t_linux_prelink <scratch dir>\n"), 2;
  char spec[64];
  check(prelink::romfs_spec("/data/f", "/data/msr/samus.cci:3135488:469812208", spec,
                            sizeof spec) &&
            strcmp(spec, "/data/msr/samus.cci:3135488:469812208") == 0,
        "an absolute RomFS file goes as given");
  check(prelink::romfs_spec("/data/f", "romfs.bin:0:4096", spec, sizeof spec) &&
            strcmp(spec, "/data/f/romfs.bin:0:4096") == 0,
        "a RomFS name is a file in the files directory");
  check(!prelink::romfs_spec("/data/a-files-directory-whose-name-is-long",
                             "a-romfs-name-that-does-not-fit:0:1", spec, 40),
        "a spec that does not fit is refused");

  char a[1100], b[1100], c[1100];
  snprintf(a, sizeof a, "%s/build-a", argv[1]);
  snprintf(b, sizeof b, "%s/build-b", argv[1]);
  snprintf(c, sizeof c, "%s/build-a-copy", argv[1]);
  put(a, "msr-linux build one");
  put(b, "msr-linux build two");
  put(c, "msr-linux build one");
  const int64_t ia = prelink::build_id(a), ib = prelink::build_id(b), ic = prelink::build_id(c);
  check(ia > 0 && ib > 0, "a readable build has a positive identity");
  check(ia != ib, "another build has another identity (the list is linked again)");
  check(ia == ic, "the same build has the same identity (a second start skips the list)");
  // FNV-1a 64 of "a" is af63dc4c8601ec8c; the top bit cleared.
  put(a, "a");
  check(prelink::build_id(a) == int64_t(0x2F63DC4C8601EC8Cu), "the identity is FNV-1a 64, top bit clear");
  snprintf(c, sizeof c, "%s/none", argv[1]);
  check(prelink::build_id(c) == 0, "no file: identity 0 (nothing is linked ahead)");
  put(b, "");
  check(prelink::build_id(b) == 0, "an empty file: identity 0");

  char t[1200];
  prelink::progress_text(shader_prep::kLink, 512, 1064, 12, t, sizeof t);
  check(strstr(t, "512 of 1064") != nullptr && strstr(t, "(12 s)") != nullptr &&
            strstr(t, "Preparing the shaders") != nullptr && strstr(t, "once") != nullptr,
        "the progress names done of total, the seconds and that it happens once");
  prelink::progress_text(shader_prep::kList, 0, 0, 3, t, sizeof t);
  check(strstr(t, "Reading the game's materials") != nullptr && strstr(t, " of ") == nullptr,
        "before the links: the reading, no count");
  prelink::vertex_text(1, 2, 21, t, sizeof t);
  check(strstr(t, "Vertex programs: 1 of 2") != nullptr && strstr(t, "(21 s)") != nullptr &&
            strstr(t, "Preparing the shaders") != nullptr,
        "the vertex programs' progress names done of total and the seconds");
  shader_prep::Outcome o = {};
  o.result = shader_prep::kIncomplete;
  snprintf(o.why, sizeof o.why, "1063 of 1064 ran, 1 failed, 0 materials undecoded");
  prelink::outcome_text(o, t, sizeof t);
  check(strstr(t, "(incomplete): 1063 of 1064 ran, 1 failed") != nullptr &&
            strstr(t, "next start tries again") != nullptr,
        "a list not whole: its reason and that the next start tries again");
  o.result = shader_prep::kFailed, o.why[0] = '\0';
  prelink::outcome_text(o, t, sizeof t);
  check(strstr(t, "(failed): no reason given") != nullptr, "a failure without a reason says so");
  o.result = shader_prep::kComplete;
  prelink::outcome_text(o, t, sizeof t);
  check(t[0] == '\0', "complete: no text");
  o.result = shader_prep::kCurrent;
  prelink::outcome_text(o, t, sizeof t);
  check(t[0] == '\0', "current: no text");

  if (g_fail == 0) printf("PASS linux_prelink\n");
  return g_fail == 0 ? 0 : 1;
}
