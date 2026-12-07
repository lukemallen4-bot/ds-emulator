cmake_minimum_required(VERSION 3.20)
project(ds_emulator CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Download and build SDL2 automatically (no separate install needed).
# Same setup works on Windows and on the Steam Deck (Linux).
include(FetchContent)
FetchContent_Declare(
  SDL2
  GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG        release-2.32.8
  GIT_SHALLOW    TRUE
)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)   # build SDL into our .exe - one file to copy
set(SDL_STATIC ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(SDL2)

# The emulator core (CPU, memory, ...) - no SDL, so it can be tested on its own.
add_library(ds_core STATIC
  src/cpu/arm_cpu.cpp
  src/cpu/arm_decode.cpp
  src/cpu/arm_exec.cpp
  src/cpu/arm_exec_memory.cpp
  src/cpu/arm_exec_multiply.cpp
  src/cpu/cp15.cpp
  src/cpu/thumb_decode.cpp
  src/cpu/thumb_exec.cpp
  src/ds/nds.cpp
  src/ds/nds_io.cpp
  src/ds/nds_gfx.cpp
  src/ds/nds_spi.cpp
  src/ds/nds_debug.cpp
  src/ds/hle_bios.cpp
  src/ds/rom.cpp
)
target_include_directories(ds_core PUBLIC src)

# The window / front end.
add_executable(ds_emulator src/main.cpp)
target_link_libraries(ds_emulator PRIVATE ds_core SDL2::SDL2main SDL2::SDL2-static)

# Tests: .\build\arm_tests.exe  or  ctest --test-dir build
enable_testing()
add_executable(arm_tests
  tests/test_main.cpp
  tests/test_arm_cpu.cpp
  tests/test_arm_exec.cpp
  tests/test_arm_memory.cpp
  tests/test_thumb.cpp
  tests/test_nds.cpp
)
# Lets the tests find tools/homebrew/hello.nds
target_compile_definitions(arm_tests PRIVATE DS_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(arm_tests PRIVATE ds_core)
add_test(NAME arm_tests COMMAND arm_tests)

# Differential fuzzing against Unicorn: see tools/fuzz/diff.py
add_executable(cpu_fuzz_harness tools/fuzz/harness.cpp)
target_link_libraries(cpu_fuzz_harness PRIVATE ds_core)

foreach(t ds_core ds_emulator arm_tests cpu_fuzz_harness)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W4)
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra)
  endif()
endforeach()
