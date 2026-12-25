# vkgl (docs/vulkan.md): the renderer's part of OpenGL ES on Vulkan, and the GL half of the
# replay and its tests linked against it. Absent when the NDK is missing (its Vulkan headers and
# glslang), as the guest target is.
# The NDK and its glslang are shader.cmake's to find (included before this file).
set(VKGL_NDK_INCLUDE "${VKGL_NDK}/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include")
if(NOT TARGET vkgl_shader OR NOT EXISTS "${VKGL_NDK_INCLUDE}/vulkan/vulkan_core.h")
  message(STATUS "vkgl: no NDK with Vulkan headers and glslang; its targets are not built")
  return()
endif()

# The Vulkan headers alone: the sysroot's include directory also holds Android's libc headers.
set(VKGL_INCLUDE "${CMAKE_BINARY_DIR}/vkgl-include")
file(MAKE_DIRECTORY "${VKGL_INCLUDE}")
foreach(dir vulkan vk_video)
  file(CREATE_LINK "${VKGL_NDK_INCLUDE}/${dir}" "${VKGL_INCLUDE}/${dir}" SYMBOLIC)
endforeach()

set(VKGL_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(VKGL_SOURCES ${VKGL_DIR}/vk.cpp ${VKGL_DIR}/gl_state.cpp ${VKGL_DIR}/gl_buffer.cpp
    ${VKGL_DIR}/gl_texture.cpp ${VKGL_DIR}/gl_framebuffer.cpp ${VKGL_DIR}/gl_program.cpp
    ${VKGL_DIR}/gl_draw.cpp ${VKGL_DIR}/gl_pipelines.cpp
    ${VKGL_DIR}/gl_pipeline_profile.cpp ${VKGL_DIR}/egl.cpp
    ${VKGL_DIR}/window.cpp ${VKGL_DIR}/trace.cpp)
get_target_property(VKGL_PICA_SOURCES pica_gl SOURCES)
# vkgl and pica_gl's sources against it, static. A second pair, `_so`, has vkgl as a shared
# library, for the tests that put their own functions in front of GL's and reach the real ones
# with dlsym(RTLD_NEXT), as they do with libGLESv3.
foreach(kind IN ITEMS STATIC SHARED)
  set(suffix "")
  if(kind STREQUAL "SHARED")
    set(suffix "_so")
  endif()
  add_library(vkgl${suffix} ${kind} ${VKGL_SOURCES})
  target_include_directories(vkgl${suffix} PUBLIC ${VKGL_DIR})
  target_include_directories(vkgl${suffix} SYSTEM PUBLIC ${VKGL_INCLUDE})
  target_link_libraries(vkgl${suffix} PUBLIC vkgl_shader Threads::Threads ${CMAKE_DL_LIBS})
  # A Vulkan struct is filled from its sType on: the rest is zero on purpose.
  target_compile_options(vkgl${suffix} PRIVATE -Wall -Wextra -Werror
                         -Wno-missing-field-initializers -fno-exceptions -fno-rtti)

  add_library(pica_gl_vk${suffix} STATIC EXCLUDE_FROM_ALL ${VKGL_PICA_SOURCES})
  target_include_directories(pica_gl_vk${suffix} PUBLIC runtime/pica/replay)
  target_compile_definitions(pica_gl_vk${suffix} PUBLIC MSR_VULKAN)
  target_link_libraries(pica_gl_vk${suffix} PUBLIC pica pica_once vkgl${suffix} Threads::Threads)
  target_compile_options(pica_gl_vk${suffix} PRIVATE -Wall -Wextra -Werror -fno-exceptions
                         -fno-rtti)
endforeach()

add_executable(pica-replay-vk runtime/pica/replay/main.cpp runtime/pica/replay/replay.cpp)
target_link_libraries(pica-replay-vk PRIVATE pica_gl_vk)
target_compile_options(pica-replay-vk PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(pica-replay-vk PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

foreach(src ${PICA_GL_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(pica_vk_${name} ${src})
  if(name STREQUAL "g_session" OR name STREQUAL "g_leftout" OR name STREQUAL "g_once")
    target_sources(pica_vk_${name} PRIVATE runtime/pica/replay/replay.cpp)
  endif()
  if(name STREQUAL "g_es31" OR name STREQUAL "g_repeats")
    target_link_libraries(pica_vk_${name} PRIVATE pica_gl_vk_so)
  else()
    target_link_libraries(pica_vk_${name} PRIVATE pica_gl_vk)
  endif()
  target_compile_options(pica_vk_${name} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  set_target_properties(pica_vk_${name} PROPERTIES OUTPUT_NAME ${name}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pica-vk")
endforeach()

# tests/vkgl/g_<name>.cpp: tests of what only vkgl has, built beside the others.
file(GLOB VKGL_GL_TESTS CONFIGURE_DEPENDS tests/vkgl/g_*.cpp)
foreach(src ${VKGL_GL_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(pica_vk_${name} ${src})
  target_include_directories(pica_vk_${name} PRIVATE app/jni)
  target_link_libraries(pica_vk_${name} PRIVATE vkgl)
  target_compile_options(pica_vk_${name} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  set_target_properties(pica_vk_${name} PROPERTIES OUTPUT_NAME ${name}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pica-vk")
endforeach()

# The proof that the validation layer is loaded and checks synchronisation (tests/vkgl/run.sh).
add_executable(vkgl_hazard tests/vkgl/hazard.cpp)
target_link_libraries(vkgl_hazard PRIVATE vkgl)
target_compile_options(vkgl_hazard PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers
                       -fno-exceptions -fno-rtti)
set_target_properties(vkgl_hazard PROPERTIES OUTPUT_NAME hazard
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/vkgl")

add_executable(app_g_blit_vk tests/app/g_blit.cpp)
target_include_directories(app_g_blit_vk PRIVATE app/jni)
target_compile_options(app_g_blit_vk PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_g_blit_vk PRIVATE pica_gl_vk)
set_target_properties(app_g_blit_vk PROPERTIES OUTPUT_NAME g_blit
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pica-vk")
