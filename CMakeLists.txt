# Builds the same library, example programs and test programs as the Makefile.
#
#   cmake -S . -B build/cmake
#   cmake --build build/cmake
#   ctest --test-dir build/cmake         (CMake 3.20 or later)
#
# For boards larger than radius 8, add -DHEXRECLAIM_MAX_RADIUS=20, say, to the
# first command, see the README.
#
# With a multi-configuration generator, such as that of Visual Studio, add
# --config Release to the second command and -C Release to the third.
#
# On Windows, the desktop program hexreclaim_gui is built as well, see the
# README; turn it off with -DHEXRECLAIM_BUILD_GUI=OFF. Its manifest, which turns
# on visual styles and high-dpi awareness, is merged by the linker with
# Microsoft's tools and embedded by the resource compiler with MinGW-w64; if
# there is none, the program still builds, and asks the system for high-dpi
# awareness at run time.
#
# To use the library from another CMake project, add this directory with
# add_subdirectory() and link to hexreclaim::hexreclaim.

cmake_minimum_required(VERSION 3.14...3.28)

project(hexreclaim
  DESCRIPTION "State, simulation, search and solver for hex_reclaim games"
  LANGUAGES C)

# Examples, tests and build-wide defaults are for builds of this project itself.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  set(HEXRECLAIM_TOP_LEVEL ON)
else()
  set(HEXRECLAIM_TOP_LEVEL OFF)
endif()

option(HEXRECLAIM_BUILD_EXAMPLES "Build the example programs"
  ${HEXRECLAIM_TOP_LEVEL})
option(HEXRECLAIM_BUILD_TESTS "Build the test programs"
  ${HEXRECLAIM_TOP_LEVEL})
option(HEXRECLAIM_BUILD_GUI "Build the Windows desktop program"
  ${HEXRECLAIM_TOP_LEVEL})
set(HEXRECLAIM_MAX_RADIUS "" CACHE STRING
  "Largest board radius, 8 to 55; empty for the default of 8")

# Without optimization the tests take far longer.
if(HEXRECLAIM_TOP_LEVEL AND NOT CMAKE_CONFIGURATION_TYPES
    AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(HEXRECLAIM_TOP_LEVEL AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang"
    AND NOT MSVC)
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(hexreclaim STATIC
  src/hexreclaim.c
  src/hexreclaim_mcts.c
  src/hexreclaim_solve.c
  src/hexreclaim_parallel.c)
add_library(hexreclaim::hexreclaim ALIAS hexreclaim)
target_include_directories(hexreclaim PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(hexreclaim PUBLIC c_std_99)
# PUBLIC: what includes the headers must agree with the library.
if(NOT HEXRECLAIM_MAX_RADIUS STREQUAL "")
  target_compile_definitions(hexreclaim PUBLIC
    HR_MAX_RADIUS=${HEXRECLAIM_MAX_RADIUS})
endif()

# Needed by the tree search only. Microsoft's toolchain has no separate math
# library.
if(UNIX OR MINGW)
  target_link_libraries(hexreclaim PUBLIC m)
endif()

# The parallel module uses the threads of the system on Windows, where no thread
# library is needed, and POSIX threads elsewhere.
if(NOT WIN32)
  set(THREADS_PREFER_PTHREAD_FLAG ON)
  find_package(Threads REQUIRED)
  target_link_libraries(hexreclaim PUBLIC Threads::Threads)
endif()

if(HEXRECLAIM_BUILD_EXAMPLES)
  foreach(name play mc solve)
    add_executable(${name} examples/${name}.c)
    target_link_libraries(${name} PRIVATE hexreclaim)
  endforeach()
endif()

# What the desktop program does besides drawing and event handling. It does not
# depend on Windows, so it is built, and tested, everywhere.
if(HEXRECLAIM_BUILD_TESTS OR (HEXRECLAIM_BUILD_GUI AND WIN32))
  add_library(hexreclaim_gui_core STATIC gui/hrgui_core.c)
  target_include_directories(hexreclaim_gui_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/gui)
  target_link_libraries(hexreclaim_gui_core PUBLIC hexreclaim)
endif()

if(HEXRECLAIM_BUILD_TESTS)
  enable_testing()
  # When cross compiling, set CMAKE_CROSSCOMPILING_EMULATOR (to wine, say) for
  # ctest to run the programs through it.
  foreach(name test_hexreclaim test_sim test_mcts test_solve test_parallel)
    add_executable(${name} tests/${name}.c)
    target_link_libraries(${name} PRIVATE hexreclaim)
    add_test(NAME ${name} COMMAND ${name})
  endforeach()
  add_executable(test_gui_core tests/test_gui_core.c)
  target_link_libraries(test_gui_core PRIVATE hexreclaim_gui_core)
  add_test(NAME test_gui_core COMMAND test_gui_core)
endif()

if(HEXRECLAIM_BUILD_GUI AND WIN32)
  set(hexreclaim_gui_sources gui/hexreclaim_gui.c)
  if(MSVC)
    # CMake gives a manifest among the sources to the manifest tool, which merges
    # it with the one that the linker makes. A manifest in a resource file
    # would be a second resource 1: error CVT1100, duplicate resource.
    list(APPEND hexreclaim_gui_sources gui/hexreclaim_gui.manifest)
  else()
    # MinGW-w64: the resource file embeds the manifest.
    include(CheckLanguage)
    check_language(RC)
    if(CMAKE_RC_COMPILER)
      enable_language(RC)
      list(APPEND hexreclaim_gui_sources gui/hexreclaim_gui.rc)
    endif()
  endif()
  # WIN32 makes it a program with windows and without a console.
  add_executable(hexreclaim_gui WIN32 ${hexreclaim_gui_sources})
  target_include_directories(hexreclaim_gui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/gui)
  target_link_libraries(hexreclaim_gui PRIVATE hexreclaim_gui_core user32 gdi32)
  if(MSVC)
    # The source holds UTF-8 text, which Microsoft's compiler must be told.
    target_compile_options(hexreclaim_gui PRIVATE /utf-8)
    target_compile_definitions(hexreclaim_gui PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
endif()
