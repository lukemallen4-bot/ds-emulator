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

add_executable(ds_emulator src/main.cpp)
target_link_libraries(ds_emulator PRIVATE SDL2::SDL2main SDL2::SDL2-static)

if(MSVC)
  target_compile_options(ds_emulator PRIVATE /W4)
else()
  target_compile_options(ds_emulator PRIVATE -Wall -Wextra)
endif()
