cmake_minimum_required(VERSION 3.15)

if(NOT UNIX)
  message(FATAL_ERROR "unix only")
endif()

find_program(CLANG_COMPILER clang)
if(CLANG_COMPILER)
  set(CMAKE_C_COMPILER ${CLANG_COMPILER})
endif()

project(wall C)

set(CMAKE_C_STANDARD 11)

option(NATIVE_BUILD "build with -march=native -mtune=native" OFF)
option(STATIC_BUILD "build statically" OFF)
option(USE_MIMALLOC "use mimalloc allocator" OFF)

add_executable(wall wall.c)

if(NATIVE_BUILD)
  target_compile_options(wall PRIVATE -march=native -mtune=native)
endif()

if(STATIC_BUILD)
  target_compile_options(wall PRIVATE -static)
endif()

set_property(TARGET wall PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_custom_command(TARGET wall POST_BUILD
    COMMAND strip --strip-unneeded $<TARGET_FILE:wall>
    COMMENT "stripping executable"
  )
endif()

find_package(X11 REQUIRED)
find_package(PkgConfig REQUIRED)

target_link_libraries(wall PRIVATE X11::X11 X11::Xinerama m)

if(USE_MIMALLOC)
  pkg_check_modules(MIMALLOC REQUIRED mimalloc)
  target_include_directories(wall PRIVATE ${MIMALLOC_INCLUDE_DIRS})
  target_link_directories(wall PRIVATE ${MIMALLOC_LIBRARY_DIRS})
  target_link_libraries(wall PRIVATE ${MIMALLOC_LIBRARIES})
endif()

install(TARGETS wall DESTINATION bin)
