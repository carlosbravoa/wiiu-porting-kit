cmake_minimum_required(VERSION 3.13)
project(quabricks C)

# Wii U port of Quabricks (sdl2-tetris). The game's sources are compiled
# as-is from its own repository; nothing there is modified.
set(GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../sdl2-tetris" CACHE PATH "sdl2-tetris checkout")
get_filename_component(GAME_DIR "${GAME_DIR}" ABSOLUTE)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../kit/wiiukit.cmake)

add_executable(quabricks
    port_main.c
    ${GAME_DIR}/tetris.c ${GAME_DIR}/graphics.c ${GAME_DIR}/input.c
    ${GAME_DIR}/hiscore.c ${GAME_DIR}/sound.c ${GAME_DIR}/logsys.c)
target_compile_options(quabricks PRIVATE -std=gnu99 -O2)

# The game's main() becomes quabricks_main(), called from port_main.c.
# tetris.c declares its own bool type; on Wii U the SDL headers pull in
# <stdbool.h> first and the two collide, so neutralise stdbool.h for that file.
set_source_files_properties(${GAME_DIR}/tetris.c PROPERTIES
    COMPILE_DEFINITIONS "main=quabricks_main;_STDBOOL_H")
# Its window is opened through the kit so it is scaled to the TV, and its
# render-target textures are created in a format the Wii U draws correctly.
set_source_files_properties(${GAME_DIR}/graphics.c PROPERTIES
    COMPILE_DEFINITIONS "SDL_CreateWindowAndRenderer=wk_create_window_and_renderer;SDL_CreateTexture=wk_create_texture"
    COMPILE_OPTIONS "-include;${WIIUKIT_DIR}/wiiukit.h")

option(QB_AUTOPLAY "Self-playing test build" OFF)
if(QB_AUTOPLAY)
    target_compile_definitions(quabricks PRIVATE QB_AUTOPLAY)
endif()

wiiukit_setup(quabricks
    NAME "Quabricks" AUTHOR "cbravo" VERSION "1.0"
    SDL_LIBS ttf mixer
    CONTENT ${GAME_DIR}/data
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
