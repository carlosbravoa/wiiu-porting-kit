cmake_minimum_required(VERSION 3.13)
project(descent C CXX ASM)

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
    ${GAME_DIR}/wiiu/include ${GAME_DIR}/wiiu ${GAME_DIR}/include)
target_compile_options(descent PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=gnu99 -O2 -fcommon -Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types -Wno-implicit-int -Wno-return-mismatch -Wno-old-style-definition>)
# music: libADLMIDI (the fork's submodule wiiu/libADLMIDI), its software OPL3
# with Descent's own FM banks; replaces the Wii port's timidity
set(libADLMIDI_STATIC ON CACHE BOOL "" FORCE)
set(libADLMIDI_SHARED OFF CACHE BOOL "" FORCE)
set(WITH_EMBEDDED_BANKS ON CACHE BOOL "" FORCE)
set(WITH_MIDI_SEQUENCER ON CACHE BOOL "" FORCE)
set(WITH_XMI_SUPPORT OFF CACHE BOOL "" FORCE)
set(WITH_HQ_RESAMPLER OFF CACHE BOOL "" FORCE)
set(WITH_GENADLDATA OFF CACHE BOOL "" FORCE)
foreach(emu NUKED OPAL JAVA ESFMU MAME YMFM NUKED_OPL2_LLE NUKED_OPL3_LLE)
    set(USE_${emu}_EMULATOR OFF CACHE BOOL "" FORCE)
endforeach()
set(USE_DOSBOX_EMULATOR ON CACHE BOOL "" FORCE)
set(USE_HW_SERIAL OFF CACHE BOOL "" FORCE)
add_subdirectory(${GAME_DIR}/wiiu/libADLMIDI ${CMAKE_BINARY_DIR}/libADLMIDI EXCLUDE_FROM_ALL)
target_link_libraries(descent PRIVATE ADLMIDI_static z)
set_target_properties(descent PROPERTIES LINKER_LANGUAGE CXX)

if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/data/descent.hog)
    message(WARNING "Descent data missing: put descent.hog and descent.pig (v1.4a/1.5) in ${CMAKE_CURRENT_SOURCE_DIR}/data/")
endif()

wiiukit_setup(descent
    NAME "Descent" AUTHOR "Parallax; Wii port by tueidj; Wii U port by cbravo" VERSION "1.0"
    CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/data
    # the energy orb from the Epic Games Store art, made with kit/hbl_icon.py
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
