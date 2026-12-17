// The program-binary cache (runtime/pica/replay/fshader.h, set_binary_dir; vshader.h, set_lazy)
// of the separate programs: with a directory, each stage program linked from source is saved
// there, one file per vertex shader and one per fragment source, and a new cache (a new run) loads
// them without compiling the vertex shader; a new fragment source with a vertex shader already
// saved compiles only the fragment shader; a binary the driver refuses, or a file cut short,
// empty or with a wrong head, is linked from source again and rewritten; a write that fails
// leaves no file; without a directory nothing is written. On the headless GLES context of
// tests/pica (Mesa).
#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "egl.h"
#include "fshader.h"
#include "glsl_test.h"

using namespace vt;

namespace {

// MOV o0, v0; MOV o1, c0; END (descriptor 0 = .xyzw).
const uint32_t kCode[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), c(0), 0, 0), kEnd};

// Another vertex program with the same fragment source (two outputs, the same map): MOV o0, v0;
// ADD o1, c0, v1; END. Its program reads input v1, the first does not.
const uint32_t kCode2[] = {f1(kMov, o(0), v(0), 0, 0), f1(kAdd, o(1), c(0), v(1), 0), kEnd};

constexpr int kMaxFiles = 16;
struct Names {
  char name[kMaxFiles][256];
  int n = 0;
};

// The .bin files of `dir` (and, counted apart, any .part left behind).
Names list(const char* dir, uint32_t* parts = nullptr) {
  Names r;
  if (parts) *parts = 0;
  DIR* d = opendir(dir);
  if (d == nullptr) return r;
  while (const dirent* e = readdir(d)) {
    if (parts && strstr(e->d_name, ".part") != nullptr) ++*parts;
    if (strstr(e->d_name, ".bin") == nullptr || strstr(e->d_name, ".part") != nullptr) continue;
    if (r.n < kMaxFiles) snprintf(r.name[r.n++], 256, "%s", e->d_name);
  }
  closedir(d);
  return r;
}
uint32_t files(const char* dir) { return uint32_t(list(dir).n); }

// The one file of `after` not in `before` ("" when there is not exactly one).
void added(const Names& before, const Names& after, const char* dir, char* path, size_t size) {
  int found = 0;
  path[0] = '\0';
  for (int i = 0; i < after.n; ++i) {
    bool old = false;
    for (int k = 0; k < before.n; ++k) old = old || strcmp(after.name[i], before.name[k]) == 0;
    if (!old) ++found, snprintf(path, size, "%s/%s", dir, after.name[i]);
  }
  if (found != 1) path[0] = '\0';
}

bool compiled(GLuint shader) {
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  return ok == GL_TRUE;
}

bool separate(GLuint program) {
  GLint ok = GL_FALSE, sep = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  glGetProgramiv(program, GL_PROGRAM_SEPARABLE, &sep);
  return ok == GL_TRUE && sep == GL_TRUE;
}

// A pipeline of two linked separate programs, the vertex one with the uniforms c.
bool linked(const fshader::Program& p) {
  return p.pipeline != 0 && separate(p.vertex) && separate(p.fragment) &&
         glGetUniformLocation(p.vertex, "c") >= 0;
}

// One lookup through a fresh pair of caches (a new run): the program, and whether its vertex
// shader was compiled for it.
struct Got {
  uint32_t stop;
  fshader::Program program;
  bool vs_compiled;
};
Got lookup(const pica::Gpu& g, uint32_t alpha_func, bool plant = false) {
  static vshader::Cache* vc[40];
  static fshader::Cache* fc[40];
  static int n = 0;
  CHECK(n < 40);
  vc[n] = new vshader::Cache;   // kept: their programs stay alive for the checks
  fc[n] = new fshader::Cache;
  vc[n]->set_lazy(true);
  pica::VshConfig v;
  pica::Combiner c;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs && pica::combiner_config(g, &c) == pica::kNumRegs);
  uint32_t shader, inputs;
  CHECK(vc[n]->get(g, v, &shader, &inputs) == pica::kNumRegs);
  Got r = {};
  if (plant) glEnable(0xFFFF);   // an earlier GL call of the draw failed, left pending
  r.stop = fc[n]->get(c, v, shader, nullptr, &r.program, uint8_t(alpha_func), false, vc[n]);
  r.vs_compiled = compiled(shader);
  ++n;
  return r;
}

off_t size_of(const char* path) {
  struct stat st;
  return stat(path, &st) == 0 ? st.st_size : -1;
}

void clear(const char* dir) {
  char path[1100];
  DIR* d = opendir(dir);
  while (const dirent* x = readdir(d)) {
    if (x->d_name[0] == '.') continue;
    snprintf(path, sizeof path, "%s/%s", dir, x->d_name);
    unlink(path);
  }
  closedir(d);
  rmdir(dir);
}

}  // namespace

int main(int argc, char** argv) {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  char dir[] = "/tmp/g_bincache-XXXXXX";
  CHECK(mkdtemp(dir) != nullptr);
  (void)argc, (void)argv;
  GLint formats = 0;
  glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
  printf("GL_NUM_PROGRAM_BINARY_FORMATS %d\n", formats);
  CHECK(formats > 0);
  pica::Gpu g;
  const uint32_t d = desc(kAll);
  load(g, kCode, sizeof kCode / 4, &d, 1);
  uniform(g, 0, 1, 0.5f, 0.25f, 1);
  config(g, 0, 0, 2, kMap);
  pica::Gpu g2;
  load(g2, kCode2, sizeof kCode2 / 4, &d, 1);
  uniform(g2, 0, 1, 0.5f, 0.25f, 1);
  config(g2, 0, 0, 2, kMap);

  fshader::set_binary_dir(dir);
  // A first run: both stages linked from source (the vertex shader compiled), two files saved.
  Got a = lookup(g, 1);
  CHECK(a.stop == pica::kNumRegs && linked(a.program) && a.vs_compiled && files(dir) == 2);
  // A second run: both from their binaries, the vertex shader never compiled, no new file.
  Got b = lookup(g, 1);
  CHECK(b.stop == pica::kNumRegs && linked(b.program) && !b.vs_compiled && files(dir) == 2);
  // Another fragment source (alpha test function 2): one new file, the fragment program's; the
  // vertex program still from its binary, its shader not compiled (a new fragment shader does
  // not link the vertex shader again).
  Got e = lookup(g, 2);
  CHECK(e.stop == pica::kNumRegs && linked(e.program) && !e.vs_compiled && files(dir) == 3);
  // Another vertex program with the same fragment source: one new file, the vertex program's
  // (the key holds the vertex shader's source: it never loads the first's binary, whose program
  // has no input v1), the fragment program from the first's file.
  const Names three = list(dir);
  Got p1 = lookup(g2, 1);
  CHECK(p1.stop == pica::kNumRegs && linked(p1.program) && p1.vs_compiled && files(dir) == 4);
  CHECK(glGetAttribLocation(p1.program.vertex, "v1") >= 0);
  CHECK(glGetAttribLocation(a.program.vertex, "v1") < 0);
  char vpath[1100];
  added(three, list(dir), dir, vpath, sizeof vpath);
  CHECK(vpath[0] != '\0');
  const off_t whole = size_of(vpath);
  CHECK(whole > 16);
  Got p2 = lookup(g2, 1);
  CHECK(linked(p2.program) && !p2.vs_compiled && glGetAttribLocation(p2.program.vertex, "v1") >= 0);
  // A file cut short: linked from source again and rewritten whole, then loaded again.
  CHECK(truncate(vpath, 20) == 0);
  Got h = lookup(g2, 1);
  CHECK(h.stop == pica::kNumRegs && linked(h.program) && h.vs_compiled);
  CHECK(size_of(vpath) == whole && files(dir) == 4);
  Got m = lookup(g2, 1);
  CHECK(linked(m.program) && !m.vs_compiled);
  // A binary the driver refuses (its bytes changed after the header): linked from source.
  FILE* f = fopen(vpath, "r+b");
  CHECK(f != nullptr && fseek(f, 40, SEEK_SET) == 0);
  for (int i = 0; i < 64; ++i) fputc(0x5A, f);
  fclose(f);
  Got q = lookup(g2, 1);
  CHECK(q.stop == pica::kNumRegs && linked(q.program) && q.vs_compiled);
  CHECK(glGetError() == GL_NO_ERROR);
  Got q2 = lookup(g2, 1);
  CHECK(linked(q2.program) && !q2.vs_compiled);
  // An empty file: linked again and rewritten whole.
  CHECK(truncate(vpath, 0) == 0);
  Got p3 = lookup(g2, 1);
  CHECK(linked(p3.program) && p3.vs_compiled && size_of(vpath) == whole);
  // A write that fails (a full disk, here RLIMIT_FSIZE) leaves no file behind, neither .bin nor
  // .part, and the program is still linked from source.
  CHECK(unlink(vpath) == 0 && files(dir) == 3);
  struct rlimit was;
  CHECK(getrlimit(RLIMIT_FSIZE, &was) == 0);
  signal(SIGXFSZ, SIG_IGN);
  struct rlimit small = was;
  small.rlim_cur = 64;   // the 16-byte head fits, the binary does not
  CHECK(setrlimit(RLIMIT_FSIZE, &small) == 0);
  Got p4 = lookup(g2, 1);
  CHECK(setrlimit(RLIMIT_FSIZE, &was) == 0);
  signal(SIGXFSZ, SIG_DFL);
  uint32_t parts = 0;
  CHECK(p4.stop == pica::kNumRegs && linked(p4.program) && p4.vs_compiled);
  CHECK(list(dir, &parts).n == 3 && parts == 0);   // nothing of the failed write
  Got p5 = lookup(g2, 1);
  CHECK(linked(p5.program) && p5.vs_compiled && files(dir) == 4 && size_of(vpath) == whole);
  // A file whose bytes are whole but whose head is not "PICABIN1" (one letter changed) is not
  // given to the driver: linked from source and rewritten, then loaded.
  FILE* mf = fopen(vpath, "r+b");
  CHECK(mf != nullptr && fputc('Q', mf) == 'Q');
  fclose(mf);
  Got p6 = lookup(g2, 1);
  CHECK(linked(p6.program) && p6.vs_compiled);
  Got p7 = lookup(g2, 1);
  CHECK(linked(p7.program) && !p7.vs_compiled && files(dir) == 4);
  // An error a GL call raised earlier in the draw is not load_binary's to swallow. With the
  // binaries present, or the vertex one's head wrong (no GL call of its own), the lookup reports
  // it (0x111, the draw's GL-failure stop) and makes no program; a clean lookup after it still
  // loads.
  while (glGetError() != GL_NO_ERROR) {
  }
  Got e1 = lookup(g2, 1, true);
  CHECK(e1.stop == 0x111 && e1.program.pipeline == 0 && glGetError() == GL_NO_ERROR);
  Got e2 = lookup(g2, 1);
  CHECK(e2.stop == pica::kNumRegs && linked(e2.program) && !e2.vs_compiled);
  mf = fopen(vpath, "r+b");
  CHECK(mf != nullptr && fputc('Q', mf) == 'Q');
  fclose(mf);
  Got e3 = lookup(g2, 1, true);
  CHECK(e3.stop == 0x111 && e3.program.pipeline == 0 && glGetError() == GL_NO_ERROR);
  Got e4 = lookup(g2, 1);   // the bad head: linked from source, rewritten
  CHECK(e4.stop == pica::kNumRegs && linked(e4.program) && e4.vs_compiled);
  CHECK(glGetError() == GL_NO_ERROR);
  // No directory: nothing written.
  fshader::set_binary_dir(nullptr);
  CHECK(!fshader::binary_dir_set());
  Got z = lookup(g, 3);
  CHECK(linked(z.program) && z.vs_compiled && files(dir) == 4);
  clear(dir);
  return pass("bincache");
}
