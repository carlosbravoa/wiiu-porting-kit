cmake_minimum_required(VERSION 3.13)
project(installer C)

# SD Installer: keeps the kit's remote on so `./wiiu install DIR` can copy
# games to the SD card over the network. Content: the font (DejaVu, free
# licence in content/LICENSE-DejaVu.txt) and wk-remote, which switches the
# remote on for this app even without sd:/wiiu/wiiukit-remote.
include(${CMAKE_CURRENT_SOURCE_DIR}/../kit/wiiukit.cmake)

add_executable(installer main.c)
target_compile_options(installer PRIVATE -std=gnu99 -O2)
wiiukit_setup(installer
    NAME "SD Installer" AUTHOR "cbravo" VERSION "1.0"
    SDL_LIBS ttf
    CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/content)
