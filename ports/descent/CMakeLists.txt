cmake_minimum_required(VERSION 3.13)
project(descent C ASM)

# Wii U port of Descent, from the Wii port (github.com/niuus/Descent-Wii, by
# tueidj) in its fork ../../../descent-wiiu (branch wiiu). The fork's wiiu/
# folder puts libogc's calls on SDL2; the game, its software renderer and its
# PowerPC assembly build unchanged. Parallax's licence: non-commercial use.
# The game data (descent.hog and descent.pig, registered v1.4a/1.5) goes in
# data/, which is not committed.
set(GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../descent-wiiu" CACHE PATH "descent-wiiu checkout")
get_filename_component(GAME_DIR "${GAME_DIR}" ABSOLUTE)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../kit/wiiukit.cmake)

file(GLOB GAME_SOURCES
    ${GAME_DIR}/source/2d/*.c ${GAME_DIR}/source/2d/*.S
    ${GAME_DIR}/source/3d/*.c
    ${GAME_DIR}/source/bios/*.c
    ${GAME_DIR}/source/bios/timidity/*.c
    ${GAME_DIR}/source/main/*.c
    ${GAME_DIR}/source/texmap/*.c ${GAME_DIR}/source/texmap/*.S
    ${GAME_DIR}/source/vecmat/*.c ${GAME_DIR}/source/vecmat/*.S
    ${GAME_DIR}/source/util/*.c ${GAME_DIR}/source/util/*.S
    ${GAME_DIR}/wiiu/*.c)
# the Wii's own: replaced by wiiu/ (screen, start-up, timer, errors, crash handler)
# or left out (network play over the Wii's sockets)
list(FILTER GAME_SOURCES EXCLUDE REGEX "/(util/wiiwin|util/wiiinit|util/error|util/wii_exception|bios/timer|bios/ipx|main/macnet)\\.[cS]$")

add_executable(descent ${GAME_SOURCES})
target_include_directories(descent PRIVATE
    ${GAME_DIR}/wiiu/include ${GAME_DIR}/wiiu ${GAME_DIR}/include ${GAME_DIR}/source/bios/timidity)
target_compile_options(descent PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=gnu99 -O2 -fcommon -Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types -Wno-implicit-int -Wno-return-mismatch -Wno-old-style-definition>)
target_link_libraries(descent PRIVATE z)

if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/data/descent.hog)
    message(WARNING "Descent data missing: put descent.hog and descent.pig (v1.4a/1.5) in ${CMAKE_CURRENT_SOURCE_DIR}/data/")
endif()

wiiukit_setup(descent
    NAME "Descent" AUTHOR "Parallax; Wii port by tueidj; Wii U port by cbravo" VERSION "1.0"
    CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/data)
