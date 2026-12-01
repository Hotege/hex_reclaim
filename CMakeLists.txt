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

if(HEXRECLAIM_BUILD_TESTS)
  enable_testing()
  # When cross compiling, set CMAKE_CROSSCOMPILING_EMULATOR (to wine, say) for
  # ctest to run the programs through it.
  foreach(name test_hexreclaim test_sim test_mcts test_solve test_parallel)
    add_executable(${name} tests/${name}.c)
    target_link_libraries(${name} PRIVATE hexreclaim)
    add_test(NAME ${name} COMMAND ${name})
  endforeach()
endif()
