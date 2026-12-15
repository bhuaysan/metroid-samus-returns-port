cmake_minimum_required(VERSION 3.20)
project(romtool LANGUAGES CXX)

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
