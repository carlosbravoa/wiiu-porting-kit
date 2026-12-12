cmake_minimum_required(VERSION 3.13)
project(hello C)

# Adjust if the project does not live next to the kit.
include(${CMAKE_CURRENT_SOURCE_DIR}/../kit/wiiukit.cmake)

add_executable(hello main.c)
wiiukit_setup(hello
    NAME "Hello Wii U" AUTHOR "me" VERSION "0.1"
    CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/content
    HBL_ICON ${CMAKE_CURRENT_SOURCE_DIR}/hbl-icon.png)
