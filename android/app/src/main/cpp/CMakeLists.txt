# The native library of the app: the hexreclaim library in the root of the
# repository, plus the JNI functions in this directory.

cmake_minimum_required(VERSION 3.22.1)

project(hexreclaim_jni LANGUAGES C)

get_filename_component(HEXRECLAIM_ROOT
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
if(NOT EXISTS "${HEXRECLAIM_ROOT}/include/hexreclaim.h")
  message(FATAL_ERROR
    "The hexreclaim library was not found in ${HEXRECLAIM_ROOT}. The android "
    "directory must sit in the root of the hex_reclaim repository.")
endif()

# Also in debug builds: without optimization the computer plays far weaker.
add_compile_options(-O2)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_subdirectory("${HEXRECLAIM_ROOT}" hexreclaim EXCLUDE_FROM_ALL)

add_library(hexreclaim_jni SHARED hexreclaim_jni.c)
target_link_libraries(hexreclaim_jni PRIVATE hexreclaim::hexreclaim)
if(ANDROID)
  # For devices with 16 KB pages; the default from NDK r28 on.
  target_link_options(hexreclaim_jni PRIVATE "-Wl,-z,max-page-size=16384")
endif()
