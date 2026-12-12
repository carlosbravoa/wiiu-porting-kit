cmake_minimum_required(VERSION 3.16)
project(taxi CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Wii U port of Pastel Taxi (low-poly-city-taxi). The game's sources are
# compiled as-is from its own repository; nothing there is modified.
set(GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../low-poly-city-taxi-wiiu" CACHE PATH "Pastel Taxi Wii U fork (branch wiiu of low-poly-city-taxi)")
get_filename_component(GAME_DIR "${GAME_DIR}" ABSOLUTE)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../kit/wiiukit.cmake)

file(GLOB GAME_SRC ${GAME_DIR}/src/*.cpp)
add_executable(taxi port_main.cpp ${GAME_SRC})
target_compile_options(taxi PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -ffp-contract=off)

# The game's main() becomes taxi_main(), called from port_main.cpp.
set_source_files_properties(${GAME_DIR}/src/main.cpp PROPERTIES COMPILE_DEFINITIONS main=taxi_main)
# The console's socket library has no MSG_NOSIGNAL (and no SIGPIPE to suppress).
set_source_files_properties(${GAME_DIR}/src/net.cpp PROPERTIES COMPILE_DEFINITIONS MSG_NOSIGNAL=0)
# ui.cpp converts glyphs to SDL_PIXELFORMAT_ABGR8888 and reads alpha as byte 3, which
# only holds on little-endian machines (upstream fix: ask for SDL_PIXELFORMAT_RGBA32).
set_source_files_properties(${GAME_DIR}/src/ui.cpp PROPERTIES
    COMPILE_DEFINITIONS SDL_ConvertSurfaceFormat=wk_SDL_ConvertSurfaceFormat_bytes)
# Assets and saves: the game builds its paths from SDL_GetBasePath / SDL_GetPrefPath.
target_compile_options(taxi PRIVATE "SHELL:-include ${WIIUKIT_DIR}/wiiukit_paths.h")
# The game opens controller 0 only, which on the console is always the GamePad: let a Pro
# Controller (or whichever pad is in use) drive it too. port_main.cpp calls wk_pads_any().
target_compile_options(taxi PRIVATE "SHELL:-include ${WIIUKIT_DIR}/wiiukit_pads.h")

# Optional self-driving test build: -DTAXI_SCRIPT="start:1,w:2000"
set(TAXI_SCRIPT "" CACHE STRING "Input script passed to the game (testing)")
if(TAXI_SCRIPT)
    target_compile_definitions(taxi PRIVATE TAXI_SCRIPT="${TAXI_SCRIPT}")
endif()

wiiukit_setup(taxi
    NAME "Pastel Taxi" APP pastel-taxi AUTHOR "cbravo" VERSION "1.0"
    SDL_LIBS ttf
    CONTENT ${GAME_DIR}/assets CONTENT_DEST assets
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
wiiukit_use_gl(taxi)
wiiukit_gl_shaders(taxi SOURCES ${GAME_DIR}/src/render.cpp ${GAME_DIR}/src/ui.cpp)
