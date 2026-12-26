cmake_minimum_required(VERSION 3.18)
project(worldboxnative C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Dobby inline-hooking, VENDORED (mod/vendor/Dobby) — FetchContent clones
# made CI failures undebuggable from the sandbox (no log access), and a
# vendored copy builds identically everywhere. Source: jmpews/Dobby
# master (depth-1 clone, 2026-12-25); .git removed by design.
add_subdirectory(vendor/Dobby)

add_library(worldboxnative SHARED src/main.cpp)
# Link Dobby STATICALLY: the sideload split ships only
# libworldboxnative.so; a shared libdobby.so DT_NEEDED would fail to
# loadLibrary on device. dobby_static is built by vendor/Dobby.
target_link_libraries(worldboxnative dobby_static log dl)
target_compile_options(worldboxnative PRIVATE -Wall -Wextra -Wno-unused-parameter)
