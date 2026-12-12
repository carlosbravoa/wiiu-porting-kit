cmake_minimum_required(VERSION 3.13)
project(opentyrian C)

# Wii U port of OpenTyrian2000. The game's sources are compiled as-is from
# its own checkout; nothing there is modified. The Tyrian 2000 data
# (freeware, camanis.net/tyrian/tyrian2000.zip) goes in data/tyrian2000/,
# which is not committed.
set(GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../opentyrian2000" CACHE PATH "opentyrian2000 checkout")
get_filename_component(GAME_DIR "${GAME_DIR}" ABSOLUTE)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../kit/wiiukit.cmake)

file(GLOB GAME_SOURCES ${GAME_DIR}/src/*.c)
add_executable(opentyrian port_main.c ${GAME_SOURCES})
target_compile_options(opentyrian PRIVATE -std=gnu99 -O2 -Wno-format-truncation)
# no WITH_NETWORK: network play needs SDL2_net and a second console
target_compile_definitions(opentyrian PRIVATE TARGET_UNIX NDEBUG TYRIAN_DIR="data")

# The game's main() becomes opentyrian_main(), called from port_main.c.
set_source_files_properties(${GAME_DIR}/src/opentyr.c PROPERTIES
    COMPILE_DEFINITIONS "main=opentyrian_main")
# It opens a 320x200 window and sizes it to its scaler: on the Wii U the
# window is the TV's 1280x720, and the game letterboxes into that itself.
set_source_files_properties(${GAME_DIR}/src/video.c PROPERTIES
    COMPILE_DEFINITIONS "SDL_CreateWindow=wk_create_window;SDL_SetWindowSize=wk_set_window_size"
    COMPILE_OPTIONS "-include;${WIIUKIT_DIR}/wiiukit.h")

if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/data/tyrian2000/tyrian1.lvl)
    message(WARNING "Tyrian 2000 data missing: unzip tyrian2000.zip into ${CMAKE_CURRENT_SOURCE_DIR}/data/")
endif()

wiiukit_setup(opentyrian
    NAME "OpenTyrian2000" AUTHOR "OpenTyrian team, Wii U port by cbravo" VERSION "1.0"
    CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/data/tyrian2000
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
