# runtime/vkgl/shader.h: glslang from the NDK's shaderc (docs/vulkan.md) as `vkgl_glslang`, and
# the GLSL ES to SPIR-V translation on it as `vkgl_shader`, with its tests. Nothing of glslang is
# copied into the repository; its generated build_info.h goes into the build directory. Without
# the NDK's sources the targets are absent and the rest builds (tests/vkgl/run.sh says so).
set(VKGL_NDK "$ENV{ANDROID_NDK}")
if(NOT VKGL_NDK)
  set(VKGL_NDK "$ENV{HOME}/Tools/android-sdk/ndk/27.2.12479018")
endif()
set(VKGL_GLSLANG "${VKGL_NDK}/sources/third_party/shaderc/third_party/glslang")
if(NOT EXISTS "${VKGL_GLSLANG}/glslang/Public/ShaderLang.h")
  message(STATUS "vkgl: no glslang at ${VKGL_GLSLANG}; the Vulkan shader targets are not built")
  return()
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)

set(VKGL_GENERATED "${CMAKE_BINARY_DIR}/vkgl-include")
add_custom_command(
  OUTPUT "${VKGL_GENERATED}/glslang/build_info.h"
  COMMAND "${Python3_EXECUTABLE}" -I -W ignore::DeprecationWarning "${VKGL_GLSLANG}/build_info.py" "${VKGL_GLSLANG}"
          -i "${VKGL_GLSLANG}/build_info.h.tmpl" -o "${VKGL_GENERATED}/glslang/build_info.h"
  DEPENDS "${VKGL_GLSLANG}/build_info.py" "${VKGL_GLSLANG}/build_info.h.tmpl"
          "${VKGL_GLSLANG}/CHANGES.md"
  VERBATIM)

# The same files as tools/build-glslang.sh, which builds them for the device.
file(GLOB VKGL_GLSLANG_SOURCES
     "${VKGL_GLSLANG}/glslang/GenericCodeGen/*.cpp"
     "${VKGL_GLSLANG}/glslang/MachineIndependent/*.cpp"
     "${VKGL_GLSLANG}/glslang/MachineIndependent/preprocessor/*.cpp")
list(APPEND VKGL_GLSLANG_SOURCES
     "${VKGL_GLSLANG}/glslang/OSDependent/Unix/ossource.cpp"
     "${VKGL_GLSLANG}/OGLCompilersDLL/InitializeDll.cpp"
     "${VKGL_GLSLANG}/SPIRV/GlslangToSpv.cpp" "${VKGL_GLSLANG}/SPIRV/InReadableOrder.cpp"
     "${VKGL_GLSLANG}/SPIRV/Logger.cpp" "${VKGL_GLSLANG}/SPIRV/SpvBuilder.cpp"
     "${VKGL_GLSLANG}/SPIRV/SpvPostProcess.cpp" "${VKGL_GLSLANG}/SPIRV/doc.cpp"
     "${VKGL_GLSLANG}/SPIRV/disassemble.cpp")
add_library(vkgl_glslang STATIC ${VKGL_GLSLANG_SOURCES} "${VKGL_GENERATED}/glslang/build_info.h")
target_include_directories(vkgl_glslang SYSTEM PUBLIC "${VKGL_GLSLANG}" PRIVATE
                           "${VKGL_GENERATED}")
target_compile_definitions(vkgl_glslang PRIVATE GLSLANG_OSINCLUDE_UNIX)
# -include cstdint: SpvBuilder.h uses uint32_t without it, which GCC 15 refuses.
target_compile_options(vkgl_glslang PRIVATE -O2 -w -fno-exceptions -fno-rtti -include cstdint)
set_target_properties(vkgl_glslang PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(vkgl_glslang PUBLIC Threads::Threads)

add_library(vkgl_shader STATIC runtime/vkgl/shader.cpp)
target_include_directories(vkgl_shader PUBLIC runtime/vkgl)
target_link_libraries(vkgl_shader PRIVATE vkgl_glslang)
target_compile_options(vkgl_shader PRIVATE -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
set_target_properties(vkgl_shader PROPERTIES POSITION_INDEPENDENT_CODE ON)

# tests/vkgl/t_<name>.cpp, built as build/vkgl/t_<name> and run by tests/vkgl/run.sh. They take
# the renderer's own shader texts (runtime/pica), vshader::instanced_source() of pica_gl and the
# helpers of tests/pica.
file(GLOB VKGL_TESTS CONFIGURE_DEPENDS tests/vkgl/t_*.cpp)
foreach(src ${VKGL_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(vkgl_${name} ${src})
  target_include_directories(vkgl_${name} PRIVATE tests/pica app/jni)
  target_link_libraries(vkgl_${name} PRIVATE vkgl_shader pica_gl Threads::Threads)
  target_compile_options(vkgl_${name} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
  set_target_properties(vkgl_${name} PROPERTIES OUTPUT_NAME ${name}
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/vkgl")
endforeach()
