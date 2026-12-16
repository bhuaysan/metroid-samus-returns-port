// The test framework for runtime/pica. A test is one host program,
// tests/pica/t_<name>.cpp: it feeds command lists written by hand (never from the ROM) to a
// pica::Gpu, checks the result with CHECK() and ends with `return pass("<name>");`. CMake builds
// each into build/pica/t_<name>; tests/run.sh runs it and needs exit 0 and the last line
// "PASS <name>". The first CHECK that fails prints "FAIL t_<name>.cpp:<line> <expression>" and
// ends the program with exit 1.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pica.h"

#define CHECK(e)                                                                         \
  do {                                                                                   \
    if (!(e)) {                                                                          \
      const char* f_ = strrchr(__FILE__, '/');                                           \
      printf("FAIL %s:%d %s\n", f_ ? f_ + 1 : __FILE__, __LINE__, #e);                   \
      exit(1);                                                                           \
    }                                                                                    \
  } while (0)

// A command header ("Command Header", 3dbrew GPU/Internal Registers): register id in bits
// 0-15, parameter mask in 16-19, number of extra parameters in 20-27, consecutive mode in 31.
constexpr uint32_t hdr(uint32_t id, uint32_t mask, uint32_t extra, bool consecutive) {
  return id | mask << 16 | extra << 20 | (consecutive ? 0x80000000u : 0u);
}

// The STOP line of a status, as tests compare it.
inline bool line_is(const pica::Status& s, const char* want) {
  char buf[96];
  return strcmp(pica::format_stop(s, buf, sizeof buf), want) == 0;
}

inline int pass(const char* name) {
  printf("PASS %s\n", name);
  return 0;
}
