/* Test-only (tests/pica/run.sh): an LD_PRELOAD that makes a GL call of pica-replay fail
 * without a hook in the code under test. With GLFAIL_NTH=n the n-th glBindFramebuffer(
 * GL_FRAMEBUFFER, ...) of the process leaves GL_INVALID_ENUM (0x0500) pending, which the next
 * glGetError check of the replay's own meets. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>

void glBindFramebuffer(unsigned target, unsigned fb) {
  static void (*real)(unsigned, unsigned);
  static void (*enable)(unsigned);
  static int calls;
  if (!real) {
    real = (void (*)(unsigned, unsigned))dlsym(RTLD_NEXT, "glBindFramebuffer");
    enable = (void (*)(unsigned))dlsym(RTLD_NEXT, "glEnable");
  }
  real(target, fb);
  const char* nth = getenv("GLFAIL_NTH");
  if (nth && target == 0x8D40 /* GL_FRAMEBUFFER */ && ++calls == atoi(nth)) enable(0xFFFF);
}
