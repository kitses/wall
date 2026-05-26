cmake_minimum_required(VERSION 3.15)

if(NOT UNIX)
  message(FATAL_ERROR "unix only")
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

find_package(PkgConfig REQUIRED)
pkg_check_modules(GDKPIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)

find_package(X11 REQUIRED)
target_link_libraries(wall PRIVATE X11::X11 X11::Xinerama PkgConfig::GDKPIXBUF m)

if(USE_MIMALLOC)
  find_package(mimalloc REQUIRED)
  target_link_libraries(wall PRIVATE mimalloc)
endif()

install(TARGETS wall DESTINATION bin)
