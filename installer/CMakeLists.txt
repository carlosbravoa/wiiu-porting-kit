cmake_minimum_required(VERSION 3.13)
project(installer C)

# SD Installer: keeps the kit's remote on so `./wiiu install DIR` can copy
# games to the SD card over the network. The font (font/, DejaVu, free
# licence in font/LICENSE-DejaVu.txt) is built into the program; content/ has wk-remote, which switches the
# remote on for this app even without sd:/wiiu/wiiukit-remote.
include(${CMAKE_CURRENT_SOURCE_DIR}/../kit/wiiukit.cmake)

# the font goes into the program as well (see main.c)
set(FONT ${CMAKE_CURRENT_SOURCE_DIR}/font/DejaVuSans.ttf)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/font_data.c
    COMMAND ${CMAKE_COMMAND} -DIN=${FONT} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/font_data.c -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${FONT} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake)
add_executable(installer main.c ${CMAKE_CURRENT_BINARY_DIR}/font_data.c)
target_compile_options(installer PRIVATE -std=gnu99 -O2)
wiiukit_setup(installer
    NAME "SD Installer" AUTHOR "cbravo" VERSION "1.0"
    SDL_LIBS ttf
    CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/content
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
