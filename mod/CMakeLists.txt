cmake_minimum_required(VERSION 3.18)
project(worldboxnative C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Dobby inline-hooking (fetched at configure time; pin a tag once the
# spike builds green — unpinned FetchContent is a CI-cache hazard).
include(FetchContent)
FetchContent_Declare(
    dobby
    GIT_REPOSITORY https://github.com/jmpews/Dobby.git
    GIT_TAG master
)
FetchContent_MakeAvailable(dobby)

add_library(worldboxnative SHARED src/main.cpp)
target_link_libraries(worldboxnative dobby log dl)
target_compile_options(worldboxnative PRIVATE -Wall -Wextra -Wno-unused-parameter)
