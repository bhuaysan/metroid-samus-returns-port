// Every register id's STOP line carries the name the generated table gives it. t_stop accepts
// the bare or the named tail for any id, and t_names pins
// five ids; here all 0x300 ids are checked against runtime/pica/pica_names.inc itself, read as
// text from the repository root (tests/run.sh's working directory), so a table that prints the
// name of the neighbouring id, drops a name or a hex form, or is indexed by something else than
// the id fails. (tests/run.sh also checks that the .inc equals the generator's output.)
// Ids from kNumRegs up have no name: "pica: STOP 0x300 frame 5".
#include "pica_test.h"

int main() {
  FILE* f = fopen("runtime/pica/pica_names.inc", "r");
  CHECK(f != nullptr);
  static char text[1 << 16];
  const size_t n = fread(text, 1, sizeof text - 1, f);
  fclose(f);
  CHECK(n > 0 && n < sizeof text - 1);
  text[n] = 0;

  // Entries: after the two comment lines, 0x300 comma-separated items: nullptr or "NAME".
  char* p = text;
  for (int line = 0; line < 2; ++line) {
    p = strchr(p, '\n');
    CHECK(p != nullptr);
    ++p;
  }
  uint32_t named = 0;
  for (uint32_t id = 0; id < pica::kNumRegs; ++id) {
    while (*p == ' ' || *p == '\n') ++p;
    char want[96];
    pica::Status s;
    s.stop = pica::Stop::kRegister;
    s.id = id;
    s.frame = 5;
    if (strncmp(p, "nullptr,", 8) == 0) {
      snprintf(want, sizeof want, "pica: STOP 0x%03X frame 5", id);
      p += 8;
    } else {
      CHECK(*p == '"');
      const char* q = strchr(p + 1, '"');
      CHECK(q != nullptr && q[1] == ',');
      snprintf(want, sizeof want, "pica: STOP %.*s (0x%03X) frame 5", int(q - (p + 1)), p + 1, id);
      p = const_cast<char*>(q) + 2;
      ++named;
    }
    if (!line_is(s, want)) {
      char got[96];
      printf("id 0x%03X: got \"%s\", want \"%s\"\n", id, pica::format_stop(s, got, sizeof got), want);
      CHECK(false);
    }
  }
  while (*p == ' ' || *p == '\n') ++p;
  CHECK(*p == 0);              // exactly 0x300 entries
  CHECK(named > 0 && named < pica::kNumRegs);   // some ids have a name, some (stored-only ones) do not

  // Past the table: the bare form, also for ids that would index one past it.
  pica::Status s;
  s.stop = pica::Stop::kRegister;
  s.frame = 5;
  s.id = pica::kNumRegs;
  CHECK(line_is(s, "pica: STOP 0x300 frame 5"));
  s.id = 0xFFFF;
  CHECK(line_is(s, "pica: STOP 0xFFFF frame 5"));
  return pass("stopnames");
}
