// Where the Vulkan renderer keeps its pipeline cache and the list of the pipelines earlier runs
// made (runtime/vkgl/vkgl.h): both beside the program binaries. Named before every eglInitialize
// that may be the process's first, which opens the device and reads the cache: the run's render
// thread's and the program list's (shaders.cpp).
#pragma once

#ifdef MSR_VULKAN
#include <stdio.h>

#include <atomic>

#include "vkgl.h"
#endif

// --ei pipetest, a developer's extra to measure a start without the files, which stay as they
// are: 1 the pipeline cache starts empty (and is written as pipelines.vk.test), 2 the list
// starts empty (and is written as pipelines.list.test). From bit 2 on, a profile of the listed
// pipelines instead of making them (vkgl.h set_pipeline_profile): 4 * what, plus 256 * the first
// one, plus 65536 * how many (0: all).
#ifdef MSR_VULKAN
inline std::atomic<int> g_pipeline_test{0};

inline void pipeline_files(const char* files) {
  const int test = g_pipeline_test.load();
  const uint32_t bits = uint32_t(test);
  vkgl::set_pipeline_profile(bits >> 2 & 63, bits >> 8 & 255, bits >> 16 ? bits >> 16 : 1024);
  char path[1300];
  snprintf(path, sizeof path, "%s/shader-cache/pipelines.vk%s", files, test & 1 ? ".test" : "");
  vkgl::set_pipeline_cache(path, (test & 1) == 0);
  snprintf(path, sizeof path, "%s/shader-cache/pipelines.list%s", files, test & 2 ? ".test" : "");
  vkgl::set_pipeline_list(path, (test & 2) == 0);
}
#endif
