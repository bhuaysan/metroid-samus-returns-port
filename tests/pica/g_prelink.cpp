// The programs linked before play (fshader.h prelink) and the log of links in play
// (set_link_log), on the headless GLES context of tests/pica (Mesa). prelink saves each stage
// program under exactly the file a draw's get() looks up: after the vertex and the fragment
// source are prelinked, a new run's get() of that draw loads both (the vertex shader never
// compiled), makes no new file and logs no link; a second prelink of a source is kCached and
// writes nothing; a source that does not compile, or no binary directory, is kFailed with no
// file. A draw whose fragment source was not prelinked links it in play and is logged once, with
// its stage, GLSL hash, the file it saved and a time; one that loads is not logged.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <initializer_list>

#include "egl.h"
#include "fshader.h"
#include "glsl_test.h"

using namespace vt;

namespace {

// MOV o0, v0; MOV o1, c0; END (descriptor 0 = .xyzw).
const uint32_t kCode[] = {f1(kMov, o(0), v(0), 0, 0), f1(kMov, o(1), c(0), 0, 0), kEnd};

int files(const char* dir) {
  int n = 0;
  DIR* d = opendir(dir);
  if (d == nullptr) return -1;
  while (const dirent* e = readdir(d))
    if (e->d_name[0] != '.') ++n;
  closedir(d);
  return n;
}

bool has(const char* dir, uint64_t key) {
  char path[1200];
  snprintf(path, sizeof path, "%s/%016llx.bin", dir, (unsigned long long)key);
  struct stat st;
  return stat(path, &st) == 0 && st.st_size > 16;
}

// Every file in `dir` cut to `num`/`den` of its size (0/1: emptied), as a power loss after the
// cache's rename may leave it; the number of files cut.
int cut_all(const char* dir, long num, long den) {
  int n = 0;
  DIR* d = opendir(dir);
  if (d == nullptr) return -1;
  while (const dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
    struct stat st;
    if (stat(path, &st) == 0 && truncate(path, st.st_size * num / den) == 0) ++n;
  }
  closedir(d);
  return n;
}

// Every file in `dir` is a whole saved binary (more than its 16-byte head), none a .part.
bool all_whole(const char* dir) {
  DIR* d = opendir(dir);
  if (d == nullptr) return false;
  bool ok = true;
  while (const dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
    struct stat st;
    ok = ok && strstr(e->d_name, ".part") == nullptr && stat(path, &st) == 0 && st.st_size > 16;
  }
  closedir(d);
  return ok;
}

uint64_t fnv(const char* s) {
  uint64_t h = 0xCBF29CE484222325u;
  for (; *s != '\0'; ++s) h = (h ^ uint8_t(*s)) * 0x100000001B3u;
  return h;
}

struct Logged {
  int n = 0;
  char stage[16] = "";
  uint64_t glsl = 0, key = 0;
  double ms = -1;
} g_logged;

// The binary loads a draw made (set_load_log): how many, how many the driver refused, the
// stages seen (bit 0 vertex, bit 1 fragment).
struct Loads {
  int n, refused;
  uint32_t stages;
} g_loads;

void on_load(const char* stage, uint64_t, double ms, bool ok) {
  ++g_loads.n;
  if (!ok) ++g_loads.refused;
  if (strcmp(stage, "vertex") == 0) g_loads.stages |= 1;
  if (strcmp(stage, "fragment") == 0) g_loads.stages |= 2;
  if (ms < 0) g_loads.stages |= 0x80;  // a time that cannot be
}

void on_link(const char* stage, uint64_t glsl, uint64_t key, double ms) {
  ++g_logged.n;
  snprintf(g_logged.stage, sizeof g_logged.stage, "%s", stage);
  g_logged.glsl = glsl, g_logged.key = key, g_logged.ms = ms;
}

// One draw's lookup through a fresh pair of caches (a new run).
struct Got {
  uint32_t stop;
  fshader::Program program;
  bool vs_compiled;
};
Got lookup(const pica::Gpu& g, uint8_t alpha_func) {
  static vshader::Cache* vc[8];
  static fshader::Cache* fc[8];
  static int n = 0;
  CHECK(n < 8);
  vc[n] = new vshader::Cache;  // kept: their programs stay alive for the checks
  fc[n] = new fshader::Cache;
  vc[n]->set_lazy(true);
  pica::VshConfig v;
  pica::Combiner c;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs && pica::combiner_config(g, &c) == pica::kNumRegs);
  uint32_t shader, inputs;
  CHECK(vc[n]->get(g, v, &shader, &inputs) == pica::kNumRegs);
  Got r = {};
  r.stop = fc[n]->get(c, v, shader, nullptr, &r.program, alpha_func, pica::kCountNone, vc[n]);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  r.vs_compiled = ok == GL_TRUE;
  ++n;
  return r;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  char dir[] = "/tmp/g_prelink-XXXXXX";
  CHECK(mkdtemp(dir) != nullptr);
  pica::Gpu g;
  const uint32_t d = desc(kAll);
  load(g, kCode, sizeof kCode / 4, &d, 1);
  uniform(g, 0, 1, 0.5f, 0.25f, 1);
  config(g, 0, 0, 2, kMap);
  pica::VshConfig v;
  pica::Combiner c;
  CHECK(pica::vsh_config(g, &v) == pica::kNumRegs && pica::combiner_config(g, &c) == pica::kNumRegs);
  char *vs = nullptr, *fs = nullptr, *fs2 = nullptr;
  uint32_t inputs = 0;
  CHECK(pica::vsh_glsl(g, v, &vs, &inputs) == pica::kNumRegs);
  CHECK(pica::combiner_glsl(c, v, nullptr, &fs, 1, pica::kCountNone) == pica::kNumRegs);
  CHECK(pica::combiner_glsl(c, v, nullptr, &fs2, 2, pica::kCountNone) == pica::kNumRegs);

  // No directory: nothing linked, nothing written.
  fshader::set_binary_dir(nullptr);
  CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kFailed);
  fshader::set_binary_dir(dir);
  fshader::set_link_log(on_link);
  fshader::set_load_log(on_load);
  // The vertex and the fragment program before play: one file each; again: cached, no file.
  CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kLinked && files(dir) == 1);
  CHECK(fshader::prelink(false, fs) == fshader::Prelinked::kLinked && files(dir) == 2);
  CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kCached && files(dir) == 2);
  CHECK(fshader::prelink(false, fs) == fshader::Prelinked::kCached && files(dir) == 2);
  CHECK(g_logged.n == 0);  // a link before play is not a link in play
  // A source that does not compile: failed, no file (and no .part).
  CHECK(fshader::prelink(false, "#version 310 es\nnot glsl\n") == fshader::Prelinked::kFailed);
  CHECK(fshader::prelink(true, "#version 310 es\nnot glsl\n") == fshader::Prelinked::kFailed);
  CHECK(files(dir) == 2);
  // A source that links but whose binary cannot be saved (the directory is gone): failed, not
  // linked, so that no record is kept for files that are missing.
  {
    char gone[1200];
    snprintf(gone, sizeof gone, "%s/gone", dir);
    fshader::set_binary_dir(gone);
    CHECK(fshader::prelink(false, fs2) == fshader::Prelinked::kFailed);
    CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kFailed);
    fshader::set_binary_dir(dir);
    CHECK(files(dir) == 2);
  }
  // The draw in a new run: both programs from the files prelink wrote, no compile, no new file,
  // nothing logged as a link; both loads logged as loads, taken. prelink's own loads (kCached
  // above) are no draw's and were not logged.
  CHECK(g_loads.n == 0);
  Got a = lookup(g, 1);
  CHECK(a.stop == pica::kNumRegs && a.program.pipeline != 0 && !a.vs_compiled);
  CHECK(files(dir) == 2 && g_logged.n == 0);
  CHECK(g_loads.n == 2 && g_loads.refused == 0 && g_loads.stages == 3);
  // A draw of a source prelink() did not hold (another alpha function): its fragment program
  // links in play, logged once with its keys; the vertex program still loads (a load logged; a
  // key with no file is not).
  Got b = lookup(g, 2);
  CHECK(g_loads.n == 3 && g_loads.refused == 0);
  CHECK(b.stop == pica::kNumRegs && b.program.pipeline != 0 && !b.vs_compiled);
  CHECK(files(dir) == 3 && g_logged.n == 1 && strcmp(g_logged.stage, "fragment") == 0);
  CHECK(g_logged.glsl == fnv(fs2) && has(dir, g_logged.key) && g_logged.ms >= 0);
  // The same draw in the next run: loaded, not logged.
  Got e = lookup(g, 2);
  CHECK(e.stop == pica::kNumRegs && !e.vs_compiled && g_logged.n == 1 && files(dir) == 3);
  // A vertex program met in play with no file: linked and logged as the vertex stage.
  DIR* dd = opendir(dir);
  while (const dirent* x = readdir(dd)) {
    if (x->d_name[0] == '.') continue;
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, x->d_name);
    unlink(path);
  }
  closedir(dd);
  CHECK(fshader::prelink(false, fs) == fshader::Prelinked::kLinked);  // only the fragment one
  Got h = lookup(g, 1);
  CHECK(h.stop == pica::kNumRegs && h.vs_compiled && g_logged.n == 2);
  CHECK(strcmp(g_logged.stage, "vertex") == 0 && g_logged.glsl == fnv(vs) && has(dir, g_logged.key));
  // A program file cut short or emptied (the cache's rename is not synced: a power loss can
  // leave either under the final name) is no cached program. prelink and prelink_pair link and
  // save it again, whole; then it is cached again. In a directory of its own, so the counts
  // above stay.
  char sub[64];  // dir is /tmp/g_prelink-XXXXXX
  snprintf(sub, sizeof sub, "%s/cut", dir);
  CHECK(mkdir(sub, 0700) == 0);
  fshader::set_binary_dir(sub);
  CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kLinked);
  CHECK(fshader::prelink(false, fs) == fshader::Prelinked::kLinked && files(sub) == 2);
  for (long num : {0L, 1L}) {  // emptied, then cut to half
    CHECK(cut_all(sub, num, 2) == 2);
    CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kLinked);
    CHECK(fshader::prelink(false, fs) == fshader::Prelinked::kLinked);
    CHECK(files(sub) == 2 && all_whole(sub));
    CHECK(fshader::prelink(true, vs) == fshader::Prelinked::kCached);
    CHECK(fshader::prelink(false, fs) == fshader::Prelinked::kCached);
  }
  {
    const uint64_t pair = 0x1240124012401240u;
    char path[1200];
    snprintf(path, sizeof path, "%s/%016llx.bin", sub, (unsigned long long)pair);
    CHECK(fshader::prelink_pair(pair, vs, fs) == fshader::Prelinked::kLinked && files(sub) == 3);
    CHECK(fshader::prelink_pair(pair, vs, fs) == fshader::Prelinked::kCached);
    struct stat st;
    for (long num : {0L, 1L}) {
      CHECK(stat(path, &st) == 0 && truncate(path, st.st_size * num / 2) == 0);
      CHECK(fshader::prelink_pair(pair, vs, fs) == fshader::Prelinked::kLinked);
      CHECK(files(sub) == 3 && all_whole(sub));
      CHECK(fshader::prelink_pair(pair, vs, fs) == fshader::Prelinked::kCached);
    }
    CHECK(unlink(path) == 0);
  }
  // The draw path with both stage files emptied: refused, both linked in play (logged), saved
  // whole again - a link, never a failed draw.
  CHECK(cut_all(sub, 0, 1) == 2);
  const int logged = g_logged.n;
  const Loads loads = g_loads;
  Got k = lookup(g, 1);
  CHECK(g_loads.n == loads.n + 2 && g_loads.refused == loads.refused + 2);  // logged as refused
  CHECK(k.stop == pica::kNumRegs && k.program.pipeline != 0 && k.vs_compiled);
  CHECK(g_logged.n == logged + 2 && files(sub) == 2 && all_whole(sub));
  dd = opendir(sub);
  while (const dirent* x = readdir(dd)) {
    if (x->d_name[0] == '.') continue;
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", sub, x->d_name);
    unlink(path);
  }
  closedir(dd);
  CHECK(rmdir(sub) == 0);
  fshader::set_binary_dir(dir);
  fshader::set_link_log(nullptr);
  fshader::set_load_log(nullptr);
  CHECK((g_loads.stages & 0x80) == 0);
  free(vs), free(fs), free(fs2);
  dd = opendir(dir);
  while (const dirent* x = readdir(dd)) {
    if (x->d_name[0] == '.') continue;
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, x->d_name);
    unlink(path);
  }
  closedir(dd);
  rmdir(dir);
  return pass("prelink");
}
