cmake_minimum_required(VERSION 3.16)
project(race CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Wii U port of Low Poly Race (low-poly-race). The game's sources are compiled
# from its Wii U fork (branch wiiu of low-poly-race, a repository of its own): the adaptation to the
# console lives there, upstream is not touched.
set(GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../low-poly-race-wiiu" CACHE PATH "Low Poly Race Wii U fork (branch wiiu of low-poly-race)")
get_filename_component(GAME_DIR "${GAME_DIR}" ABSOLUTE)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../kit/wiiukit.cmake)

file(STRINGS ${GAME_DIR}/CMakeLists.txt _proj REGEX "^project\\(lowpolyrace VERSION")
string(REGEX REPLACE ".*VERSION ([0-9.]+).*" "\\1" GAME_VERSION "${_proj}")

file(GLOB GAME_SRC
    ${GAME_DIR}/src/physics/*.cpp ${GAME_DIR}/src/track/*.cpp ${GAME_DIR}/src/race/*.cpp
    ${GAME_DIR}/src/audio/*.cpp ${GAME_DIR}/src/app/*.cpp ${GAME_DIR}/src/render/*.cpp)
# issue_upload.cpp needs dlopen and libcurl: replaced by a stub (reports are not sent)
list(REMOVE_ITEM GAME_SRC ${GAME_DIR}/src/app/issue_upload.cpp)
set(NET_SRC protocol server client mirror beacon predictor session)
list(TRANSFORM NET_SRC PREPEND ${GAME_DIR}/src/net/)
list(TRANSFORM NET_SRC APPEND .cpp)

add_executable(race port_main.cpp issue_upload_stub.cpp ${GAME_SRC} ${NET_SRC} ${GAME_DIR}/third_party/enet/enet.c
    ${GAME_DIR}/wiiu/bench.cpp ${GAME_DIR}/wiiu/fastmath.cpp)
target_include_directories(race PRIVATE
    ${GAME_DIR}/src/physics ${GAME_DIR}/src/track ${GAME_DIR}/src/race ${GAME_DIR}/src/audio
    ${GAME_DIR}/src/net ${GAME_DIR}/src/render ${GAME_DIR}/src/app ${GAME_DIR}/third_party/enet ${GAME_DIR}/wiiu)
# Upstream builds with -ffp-contract=off so an online client steps the physics bit for bit like the
# server. The console build has no online play: fused multiply-adds are allowed there.
set(RACE_OPT "-O2" CACHE STRING "Optimisation flags for the game's sources")
separate_arguments(_race_opt NATIVE_COMMAND "${RACE_OPT}")
target_compile_options(race PRIVATE ${_race_opt} -Wno-unused-parameter)
if(WIIU)
    # aero.cpp keeps scratch vectors in `static thread_local` variables. An .rpx cannot hold
    # thread-local data (elf2rpl: "Unsupported relocation type 70/72", whatever -ftls-model
    # says), so there they become plain statics: safe, only the game's own thread steps the
    # cars. track.cpp's, which the terrain build's worker threads use, are one a core in the
    # fork (LPR_SCRATCH).
    set_source_files_properties(${GAME_DIR}/src/physics/aero.cpp
        PROPERTIES COMPILE_DEFINITIONS thread_local=)
endif()
# The issue-report service is left out of the console build (no URL, no token).
target_compile_definitions(race PRIVATE GIT_HASH="wiiu" BUILD_TYPE="Release" GAME_VERSION="${GAME_VERSION}"
    REPORT_URL="" REPORT_TOKEN="")

# ENet and the game's net code assume IPv6 and getifaddrs, which the console lacks: the
# kit's compat headers let them compile. Online play is therefore not available here.
if(WIIU)
    target_include_directories(race PRIVATE ${WIIUKIT_DIR}/compat/include)
    target_compile_options(race PRIVATE "SHELL:-include ${WIIUKIT_DIR}/compat/wk_net_compat.h")
endif()

# ui.cpp converts glyphs to SDL_PIXELFORMAT_ABGR8888 and reads alpha as byte 3, which only
# holds on little-endian machines (upstream fix: ask for SDL_PIXELFORMAT_RGBA32).
set_source_files_properties(${GAME_DIR}/src/render/ui.cpp PROPERTIES
    COMPILE_DEFINITIONS SDL_ConvertSurfaceFormat=wk_SDL_ConvertSurfaceFormat_bytes)

# The game's main() becomes race_main(), called from port_main.cpp.
set_source_files_properties(${GAME_DIR}/src/app/main.cpp PROPERTIES COMPILE_DEFINITIONS main=race_main)
# Assets and saves: the game builds its paths from SDL_GetBasePath / SDL_GetPrefPath.
target_compile_options(race PRIVATE "SHELL:-include ${WIIUKIT_DIR}/wiiukit_paths.h")
# The game opens the first controller it finds, which on the console is always the GamePad:
# let a Pro Controller drive it too. port_main.cpp calls wk_pads_any().
target_compile_options(race PRIVATE "SHELL:-include ${WIIUKIT_DIR}/wiiukit_pads.h")

# Optional test build: extra command-line flags for the game, e.g. -DRACE_ARGS="--ai --race 1"
set(RACE_ARGS "" CACHE STRING "Command-line flags passed to the game (testing)")
if(RACE_ARGS)
    target_compile_definitions(race PRIVATE RACE_ARGS="${RACE_ARGS}")
endif()
# The fork's stage timers (src/physics/stage_clock.h), and optionally its timed race without a
# screen, run before the game starts: -DRACE_BENCH="kestrel_park 10 30" (track, cars, seconds).
target_compile_definitions(race PRIVATE LPR_STAGE_CLOCK)
set(RACE_BENCH "" CACHE STRING "Run the fork's bench at start: \"TRACK CARS SECONDS\"")
if(RACE_BENCH)
    target_compile_definitions(race PRIVATE RACE_BENCH="${RACE_BENCH}")
endif()

wiiukit_setup(race
    NAME "Low Poly Race" APP low-poly-race AUTHOR "cbravo" VERSION "${GAME_VERSION}"
    SDL_LIBS ttf
    CONTENT ${GAME_DIR}/assets CONTENT_DEST assets
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
target_link_libraries(race PRIVATE z)
wiiukit_use_gl(race)
# every pair by name: the fork's light main shaders (render.cpp, FS_LITE) share vertex and pixel halves
wiiukit_gl_shaders(race SOURCES ${GAME_DIR}/src/render/render.cpp ${GAME_DIR}/src/render/ui.cpp
    PAIRS VS_MAIN:FS_MAIN VS_DEPTH:FS_DEPTH VS_SKY:FS_SKY VS_UI:FS_UI
          VS_LITE:FS_LITE VS_LITE:FS_LITED VS_MAIN:FS_LITE VS_LITE:FS_DAY VS_NIGHT:FS_NIGHT VS_NIGHT:FS_NIGHTF)
