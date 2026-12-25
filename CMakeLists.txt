cmake_minimum_required(VERSION 3.20)
project(romtool LANGUAGES CXX)

# ccache, when it is installed: a fresh clone (the loop makes one per ticket) takes what another
# clone already compiled from the cache. A clean build of the host targets is about 150 CPU
# seconds (measured on the host, 16 cores, 2026-12-20, #229). CCACHE_BASEDIR makes the paths
# relative to the source directory, so clones in other directories share hits; CCACHE_NOHASHDIR
# keeps the working directory in -g's debug info out of the key. -DMSR_CCACHE=OFF builds without.
option(MSR_CCACHE "compile through ccache when it is installed" ON)
if(MSR_CCACHE)
  find_program(MSR_CCACHE_PROGRAM ccache)
endif()
if(MSR_CCACHE AND MSR_CCACHE_PROGRAM)
  set(msr_launcher "${CMAKE_COMMAND}" -E env "CCACHE_BASEDIR=${CMAKE_SOURCE_DIR}"
      CCACHE_NOHASHDIR=1 "${MSR_CCACHE_PROGRAM}")
  set(CMAKE_C_COMPILER_LAUNCHER ${msr_launcher})
  set(CMAKE_CXX_COMPILER_LAUNCHER ${msr_launcher})
  message(STATUS "ccache: ${MSR_CCACHE_PROGRAM}")
else()
  message(STATUS "ccache: not used")
endif()

# Host build gate: tools/preflight.sh builds here before the test areas. Each runtime import
# ticket adds its targets together with the tests that exercise them.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(romtool romtool/src/romtool.cpp)
target_compile_options(romtool PRIVATE -Wall -Wextra -Werror)
set_target_properties(romtool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# romtool's core without its main (romtool/src/romcore.h): the same source with the app's
# -fno-exceptions -fno-rtti, built as build/romcore/t_romcore.
add_executable(romtool_t_romcore tests/romtool/t_romcore.cpp romtool/src/romtool.cpp)
target_include_directories(romtool_t_romcore PRIVATE romtool/src)
target_compile_definitions(romtool_t_romcore PRIVATE ROMTOOL_NO_MAIN)
target_compile_options(romtool_t_romcore PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(romtool_t_romcore PROPERTIES OUTPUT_NAME t_romcore
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/romcore")

# The boundary between the guest and the app (runtime/shared/boundary.h): one host program per
# tests/boundary/t_<name>.cpp, built as build/boundary/t_<name> and run by tests/run.sh with a
# scratch directory.
file(GLOB BOUNDARY_TESTS CONFIGURE_DEPENDS tests/boundary/t_*.cpp)
foreach(src ${BOUNDARY_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(boundary_${name} ${src})
  target_include_directories(boundary_${name} PRIVATE runtime/shared)
  target_compile_options(boundary_${name} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  set_target_properties(boundary_${name} PROPERTIES OUTPUT_NAME ${name}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/boundary")
endforeach()

# app/jni: the host tests of the resampler, stick-click chords, picture counter, on-time count,
# recordings and private directories (tests/app/t_*.cpp), built as build/app/t_<name> and run by
# tests/run.sh.
add_executable(app_t_resample tests/app/t_resample.cpp)
target_include_directories(app_t_resample PRIVATE app/jni)
target_compile_options(app_t_resample PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_resample PRIVATE m)
set_target_properties(app_t_resample PROPERTIES OUTPUT_NAME t_resample
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The app's audio sink (app/jni/audio.cpp): the file the app runs, compiled against the AAudio and
# liblog stand-ins in tests/app/fake/ (tests/app/fake.h), as build/app/t_audio_sink.
add_executable(app_t_audio_sink tests/app/t_audio_sink.cpp tests/app/fake_audio.cpp app/jni/audio.cpp)
target_include_directories(app_t_audio_sink PRIVATE tests/app/fake tests/app app/jni)
target_compile_options(app_t_audio_sink PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_audio_sink PRIVATE m pthread)
set_target_properties(app_t_audio_sink PROPERTIES OUTPUT_NAME t_audio_sink
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# A host simulation of the sink under a model of the guest (tests/app/sim_stretch.cpp), run by hand.
add_executable(app_sim_stretch tests/app/sim_stretch.cpp tests/app/fake_audio.cpp app/jni/audio.cpp)
target_include_directories(app_sim_stretch PRIVATE tests/app/fake tests/app app/jni)
target_compile_options(app_sim_stretch PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_sim_stretch PRIVATE m pthread)
set_target_properties(app_sim_stretch PROPERTIES OUTPUT_NAME sim_stretch
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

add_executable(app_t_chord tests/app/t_chord.cpp)
target_include_directories(app_t_chord PRIVATE app/jni)
target_compile_options(app_t_chord PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_chord PROPERTIES OUTPUT_NAME t_chord
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

add_executable(app_t_counter tests/app/t_counter.cpp)
target_include_directories(app_t_counter PRIVATE app/jni)
target_compile_options(app_t_counter PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_counter PROPERTIES OUTPUT_NAME t_counter
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

add_executable(app_t_ontime tests/app/t_ontime.cpp)
target_include_directories(app_t_ontime PRIVATE app/jni)
target_compile_options(app_t_ontime PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_ontime PROPERTIES OUTPUT_NAME t_ontime
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

add_executable(app_t_record tests/app/t_record.cpp)
target_include_directories(app_t_record PRIVATE app/jni)
target_compile_options(app_t_record PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_record PROPERTIES OUTPUT_NAME t_record
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

add_executable(app_t_private_dir tests/app/t_private_dir.cpp)
target_include_directories(app_t_private_dir PRIVATE app/jni)
target_compile_options(app_t_private_dir PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_private_dir PROPERTIES OUTPUT_NAME t_private_dir
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# Aiming by motion's pure half (app/jni/motion_core.cpp): gyroscope integration, bias, gravity.
add_executable(app_t_motion tests/app/t_motion.cpp app/jni/motion_core.cpp)
target_include_directories(app_t_motion PRIVATE app/jni)
target_compile_options(app_t_motion PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_motion PRIVATE m)
set_target_properties(app_t_motion PROPERTIES OUTPUT_NAME t_motion
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The in-game menu without the run (app/jni/menu.h) and its screenshot's PNG (app/jni/png_store.h),
# with the panel text and the guest's title table.
add_executable(app_t_menu tests/app/t_menu.cpp app/linux/text.cpp runtime/guest/title.cpp)
target_include_directories(app_t_menu PRIVATE app/jni runtime/guest)
target_compile_options(app_t_menu PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_menu PROPERTIES OUTPUT_NAME t_menu
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# Plain text on a panel (app/linux/text.cpp): the 5x7 font, normalisation, wrapping and drawing.
add_executable(app_t_linux_text tests/app/t_linux_text.cpp app/linux/text.cpp)
target_include_directories(app_t_linux_text PRIVATE app/linux)
target_compile_options(app_t_linux_text PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_linux_text PROPERTIES OUTPUT_NAME t_linux_text
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The Linux shell's host tests: panels and presents over a fake DRM device (kms.cpp), the
# display clock (platform_linux.cpp), the core on that platform, the ALSA sink over a fake PCM,
# evdev input, first-start links, the command line and the BananaOS import helper.
add_executable(app_t_linux_kms tests/app/t_linux_kms.cpp app/linux/kms.cpp)
target_include_directories(app_t_linux_kms PRIVATE app/linux app/jni)
target_compile_options(app_t_linux_kms PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_linux_kms PROPERTIES OUTPUT_NAME t_linux_kms
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_clock tests/app/t_linux_clock.cpp app/linux/platform_linux.cpp
               app/linux/kms.cpp)
target_include_directories(app_t_linux_clock PRIVATE app/linux app/jni)
target_compile_options(app_t_linux_clock PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_linux_clock PROPERTIES OUTPUT_NAME t_linux_clock
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_core tests/app/t_linux_core.cpp tests/app/fake_platform.cpp
               tests/app/fake_choreographer.cpp
               tests/app/fake_audio.cpp app/jni/app.cpp
               app/linux/platform_linux.cpp app/linux/kms.cpp app/linux/standins.cpp
               app/linux/audio_alsa.cpp app/jni/input_core.cpp app/linux/text.cpp
               runtime/guest/title.cpp)
target_include_directories(app_t_linux_core PRIVATE tests/app/fake tests/app app/jni app/linux
                           runtime/pica runtime/pica/replay runtime/guest)
target_compile_definitions(app_t_linux_core PRIVATE APP_LINUX_CORE_TEST=1)
target_compile_options(app_t_linux_core PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_linux_core PRIVATE pthread ${CMAKE_DL_LIBS} m)
set_target_properties(app_t_linux_core PROPERTIES OUTPUT_NAME t_linux_core
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_audio tests/app/t_linux_audio.cpp app/linux/audio_alsa.cpp)
target_include_directories(app_t_linux_audio PRIVATE app/linux app/jni)
target_compile_options(app_t_linux_audio PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_linux_audio PRIVATE pthread)
set_target_properties(app_t_linux_audio PROPERTIES OUTPUT_NAME t_linux_audio
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_evdev tests/app/t_linux_evdev.cpp app/linux/evdev.cpp
               app/jni/input_core.cpp runtime/guest/title.cpp)
target_include_directories(app_t_linux_evdev PRIVATE app/linux app/jni runtime/guest)
target_compile_options(app_t_linux_evdev PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_linux_evdev PRIVATE pthread m)
set_target_properties(app_t_linux_evdev PROPERTIES OUTPUT_NAME t_linux_evdev
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_evdev_edges tests/app/t_linux_evdev_edges.cpp app/linux/evdev.cpp
               app/jni/input_core.cpp runtime/guest/title.cpp)
target_include_directories(app_t_linux_evdev_edges PRIVATE app/linux app/jni runtime/guest)
target_compile_options(app_t_linux_evdev_edges PRIVATE -Wall -Wextra -Werror -fno-exceptions
                       -fno-rtti)
target_link_libraries(app_t_linux_evdev_edges PRIVATE pthread m)
set_target_properties(app_t_linux_evdev_edges PROPERTIES OUTPUT_NAME t_linux_evdev_edges
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_prelink tests/app/t_linux_prelink.cpp app/linux/prelink.cpp)
target_include_directories(app_t_linux_prelink PRIVATE app/linux app/jni)
target_compile_options(app_t_linux_prelink PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_linux_prelink PROPERTIES OUTPUT_NAME t_linux_prelink
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_executable(app_t_linux_cli tests/app/t_linux_cli.cpp app/linux/cli.cpp app/linux/message.cpp)
target_include_directories(app_t_linux_cli PRIVATE app/linux app/jni)
target_compile_options(app_t_linux_cli PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_t_linux_cli PROPERTIES OUTPUT_NAME t_linux_cli
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
# msr-import, the Linux shell's import helper (import_cache.h), built for the host as
# build/app/msr-import for tests/app/check-banana.sh.
add_executable(app_msr_import app/linux/import_main.cpp app/linux/import_cache.cpp
               romtool/src/romtool.cpp)
target_include_directories(app_msr_import PRIVATE app/linux romtool/src)
target_compile_definitions(app_msr_import PRIVATE ROMTOOL_NO_MAIN)
target_compile_options(app_msr_import PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(app_msr_import PROPERTIES OUTPUT_NAME msr-import
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The touch mapping and circle pad (app/jni/input.h) against blit::place (app/jni/blit.h).
add_executable(app_t_touch tests/app/t_touch.cpp)
target_include_directories(app_t_touch PRIVATE app/jni)
target_compile_options(app_t_touch PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_touch PRIVATE m)
set_target_properties(app_t_touch PROPERTIES OUTPUT_NAME t_touch
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The first start's link pool and stamp without the run (app/jni/shader_prep.h).
add_executable(app_t_shader_prep tests/app/t_shader_prep.cpp)
target_include_directories(app_t_shader_prep PRIVATE app/jni)
target_compile_options(app_t_shader_prep PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_t_shader_prep PRIVATE pthread)
set_target_properties(app_t_shader_prep PROPERTIES OUTPUT_NAME t_shader_prep
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The app's blit on the host's GLES 3.2 (app/jni/blit.h): placement, shaders and pixels.
add_executable(app_g_blit tests/app/g_blit.cpp)
target_include_directories(app_g_blit PRIVATE app/jni)
target_compile_options(app_g_blit PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_g_blit PRIVATE pica_gl)
set_target_properties(app_g_blit PROPERTIES OUTPUT_NAME g_blit
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# runtime/pica: the PICA200 command processor, no GL. Host code, 64-bit here and later Android
# arm64: no exceptions, no RTTI.
add_library(pica STATIC runtime/pica/pica.cpp runtime/pica/draw.cpp runtime/pica/transfer.cpp
            runtime/pica/vsh.cpp runtime/pica/combiner.cpp runtime/pica/texture.cpp
            runtime/pica/texunit.cpp runtime/pica/fog.cpp runtime/pica/lighting.cpp)
target_include_directories(pica PUBLIC runtime/pica)
target_compile_options(pica PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)

# The program list (runtime/pica/replay/shaderlist.h): no GL, so it is its own library beside
# pica_gl; the app compiles it with the rest of runtime/pica/replay.
add_library(pica_list STATIC runtime/pica/replay/shaderlist.cpp)
target_include_directories(pica_list PUBLIC runtime/pica/replay)
target_link_libraries(pica_list PUBLIC pica)
target_compile_options(pica_list PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)

# The links before play (app/jni/shader_link.cpp) on a stand-in EGL, GL, fshader and vshader,
# with the real program list over a synthetic RomFS (tests/app/t_shader_link.cpp).
add_executable(app_t_shader_link tests/app/t_shader_link.cpp app/jni/shader_link.cpp)
target_include_directories(app_t_shader_link PRIVATE app/jni runtime/pica/replay tests/pica)
# shader_link.cpp: o.why is 256 bytes and takes the 1200-byte cache path; host GCC at -O2 warns
# of truncation.
target_compile_options(app_t_shader_link PRIVATE -Wall -Wextra -Werror -Wno-format-truncation
                       -fno-exceptions -fno-rtti)
target_link_libraries(app_t_shader_link PRIVATE pica_list pthread)
set_target_properties(app_t_shader_link PROPERTIES OUTPUT_NAME t_shader_link
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The app's portable run core on the host (tests/app/t_app.cpp over app/jni/app.cpp, audio.cpp,
# input_core.cpp, the host platform/audio/sensor stand-ins and the fake guest). The player-mode
# build leaves out renderer stops (MSR_PLAYER_MODE). build/app/t_app_player runs the same cases.
function(add_app_t_app target out)
  add_executable(${target} tests/app/t_app.cpp app/jni/app.cpp app/jni/app_android.cpp
                 app/jni/audio.cpp app/jni/input.cpp app/jni/input_core.cpp app/jni/motion.cpp
                 app/jni/motion_core.cpp app/jni/import.cpp romtool/src/romtool.cpp
                 app/jni/vsync.cpp tests/app/fake_choreographer.cpp
                 tests/app/fake_audio.cpp tests/app/fake_platform.cpp tests/app/fake_sensor.cpp
                 app/linux/text.cpp runtime/guest/title.cpp)
  target_include_directories(${target} PRIVATE tests/app/fake tests/app app/jni romtool/src
                             runtime/pica/replay runtime/pica runtime/guest)
  target_compile_definitions(${target} PRIVATE ROMTOOL_NO_MAIN)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  target_link_libraries(${target} PRIVATE m pthread ${CMAKE_DL_LIBS})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME ${out}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
endfunction()
add_app_t_app(app_t_app t_app)
add_app_t_app(app_t_app_player t_app_player)
target_compile_definitions(app_t_app_player PRIVATE MSR_PLAYER_MODE=1)

# The fake guest the run tests start as <libs>/libguest.so.
add_executable(app_fake_guest tests/app/fake_guest.cpp)
target_compile_options(app_fake_guest PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
target_link_libraries(app_fake_guest PRIVATE pthread)
set_target_properties(app_fake_guest PROPERTIES OUTPUT_NAME fake_guest
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# The draw-once numbering (runtime/pica/replay/content.h, once.h): no GL, so it is its own
# library beside pica_gl; the app compiles it with the rest of runtime/pica/replay.
add_library(pica_once STATIC runtime/pica/replay/content.cpp runtime/pica/replay/once.cpp
            runtime/pica/replay/once_feed.cpp runtime/pica/replay/once_ahead.cpp)
target_include_directories(pica_once PUBLIC runtime/pica/replay)
target_link_libraries(pica_once PUBLIC pica Threads::Threads)
target_compile_options(pica_once PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)

# Its tests: one host program per tests/pica/t_<name>.cpp, built as build/pica/t_<name> and run
# by tests/run.sh.
file(GLOB PICA_TESTS CONFIGURE_DEPENDS tests/pica/t_*.cpp)
foreach(src ${PICA_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(pica_${name} ${src})
  target_link_libraries(pica_${name} PRIVATE pica)
  target_compile_options(pica_${name} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  set_target_properties(pica_${name} PROPERTIES OUTPUT_NAME ${name}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pica")
endforeach()
target_link_libraries(pica_t_shaderlist PRIVATE pica_list)
target_link_libraries(pica_t_content PRIVATE pica_once)
target_link_libraries(pica_t_once PRIVATE pica_once)
target_link_libraries(pica_t_once_ahead PRIVATE pica_once)

# pica-replay's GL layer: the headless GLES context, PNG writer/reader and call log. Host
# only, 64-bit. Its one outside dependency is the system's Mesa EGL and GLES 3.2, found through
# pkg-config: a host without them fails here, by name, not in a test.
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(MESA_GLES REQUIRED IMPORTED_TARGET egl glesv2)
add_library(pica_gl STATIC runtime/pica/replay/png.cpp runtime/pica/replay/egl.cpp
            runtime/pica/replay/profile.cpp runtime/pica/replay/calls.cpp
            runtime/pica/replay/glcompat.cpp runtime/pica/replay/targets.cpp
            runtime/pica/replay/textures.cpp runtime/pica/replay/vshader.cpp
            runtime/pica/replay/fshader.cpp runtime/pica/replay/pairlink.cpp
            runtime/pica/replay/pipeline.cpp runtime/pica/replay/once_run.cpp
            runtime/pica/replay/once_targets.cpp)
target_include_directories(pica_gl PUBLIC runtime/pica/replay)
target_link_libraries(pica_gl PUBLIC pica pica_once PkgConfig::MESA_GLES Threads::Threads)
target_compile_options(pica_gl PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
# pica-replay: the host tool for runtime/pica's GL path (replay, clear, frames, digest, compare).
add_executable(pica-replay runtime/pica/replay/main.cpp runtime/pica/replay/replay.cpp)
target_link_libraries(pica-replay PRIVATE pica_gl)
target_compile_options(pica-replay PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(pica-replay PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# pica-live: the boundary's reader on the host, the app's frame loop without a window. It creates
# the boundary file, starts the guest command and renders each published frame through
# runtime/pica/replay.
add_executable(pica-live runtime/pica/replay/live.cpp runtime/pica/replay/replay.cpp)
target_link_libraries(pica-live PRIVATE pica_gl)
target_compile_options(pica-live PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(pica-live PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The GL tests, tests/pica/g_*.cpp, are built as build/pica/g_<name> and run like the t_ tests.
file(GLOB PICA_GL_TESTS CONFIGURE_DEPENDS tests/pica/g_*.cpp)
foreach(src ${PICA_GL_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(pica_${name} ${src})
  # g_session drives the replay's session (replay.h), g_leftout the player's mode and g_once the
  # session with draw-once on and off; all live in replay.cpp.
  if(name STREQUAL "g_session" OR name STREQUAL "g_leftout" OR name STREQUAL "g_once")
    target_sources(pica_${name} PRIVATE runtime/pica/replay/replay.cpp)
  endif()
  target_link_libraries(pica_${name} PRIVATE pica_gl)
  target_compile_options(pica_${name} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  set_target_properties(pica_${name} PROPERTIES OUTPUT_NAME ${name}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pica")
endforeach()

# The Vulkan renderer's shaders (runtime/vkgl/shader.h).
include(runtime/vkgl/shader.cmake)
# vkgl: the renderer's GL half on Vulkan (runtime/vkgl/vkgl.cmake).
include(runtime/vkgl/vkgl.cmake)

# Optional guest target. With tools/build-guest.sh and an NDK compiler present,
# build/guest/guest is part of ALL; without either one the target is simply absent, so the
# host-only build stays green.
set(GUEST_NDK "$ENV{ANDROID_NDK}")
if(NOT GUEST_NDK)
  set(GUEST_NDK "$ENV{HOME}/Tools/android-sdk/ndk/27.2.12479018")
endif()
set(GUEST_CXX "${GUEST_NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/armv7a-linux-androideabi34-clang++")
if(EXISTS "${GUEST_CXX}" AND EXISTS "${CMAKE_SOURCE_DIR}/tools/build-guest.sh")
  file(GLOB_RECURSE GUEST_SOURCES CONFIGURE_DEPENDS
       runtime/guest/* runtime/hle/* runtime/shared/*)
  add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/guest/guest"
    COMMAND ${CMAKE_COMMAND} -E env "ANDROID_NDK=${GUEST_NDK}"
            sh "${CMAKE_SOURCE_DIR}/tools/build-guest.sh" "${CMAKE_BINARY_DIR}/guest"
    DEPENDS ${GUEST_SOURCES} "${CMAKE_SOURCE_DIR}/tools/build-guest.sh"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "guest process (tools/build-guest.sh)"
    VERBATIM)
  add_custom_target(guest ALL DEPENDS "${CMAKE_BINARY_DIR}/guest/guest")
elseif(NOT EXISTS "${GUEST_CXX}")
  message(STATUS "guest process: no NDK compiler at ${GUEST_CXX}; build/guest/guest is not built")
else()
  message(STATUS "guest process: no tools/build-guest.sh yet; build/guest/guest is not built")
endif()
