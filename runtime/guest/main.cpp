// guest <code.elf>
//
// Loads the decoded 3DS program and runs it natively. Every line this process prints about
// itself starts with "guest: "; the exit code says how the run ended:
//   0  the program called ExitProcess
//   2  the image could not be loaded or patched, or an option was refused
//   3  the program issued a service call that has no handler yet (printed as STOP)
#include <stdio.h>
#include <stdlib.h>

#include "guest.h"

__thread GuestCpu g_cpu __attribute__((tls_model("local-exec")));

int main(int argc, char** argv) {
  setvbuf(stderr, nullptr, _IOLBF, 0);
  if (argc != 2) {
    fprintf(stderr, "usage: guest <code.elf>\n");
    return 2;
  }
  const char* why = "";
  Image image;
  if (!load_image(argv[1], &image, &why)) {
    fprintf(stderr, "guest: FAIL load: %s\n", why);
    return 2;
  }
  fprintf(stderr, "guest: image exec 0x%08x+0x%x end 0x%08x entry 0x%08x stack 0x%x\n",
          unsigned(image.exec_addr), unsigned(image.exec_size), unsigned(image.image_end),
          unsigned(image.entry), unsigned(image.stack_size));
  PatchStats st;
  if (!apply_patches(image, &st, &why)) {
    fprintf(stderr, "guest: FAIL patch: %s\n", why);
    return 2;
  }
  hle_init();   // fills the system pages while they are still writable
  if (!protect_image(&why)) {
    fprintf(stderr, "guest: FAIL patch: %s\n", why);
    return 2;
  }
  fprintf(stderr, "guest: patch svc=%u tls=%u barrier=%u cond_svc_like=%u stub_bytes=%u\n", st.svc,
          st.tls, st.barrier, st.cond_svc_like, st.stub_bytes);
  fprintf(stderr, "guest: net seccomp=%s\n", install_svc_net() ? "on" : "off");
  g_cpu.guest_tls = kTlsBase;   // the main thread owns the first thread-local block
  fprintf(stderr, "guest: enter pc=0x%08x sp=0x%08x\n", unsigned(image.entry), unsigned(kStackTop));
  guest_enter(image.entry, kStackTop, 0);
}
