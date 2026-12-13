# wiiukit.cmake: include() this from a game's CMakeLists.txt.
#
#   include(/path/to/kit/wiiukit.cmake)
#   add_executable(mygame main.c ...)
#   wiiukit_setup(mygame
#       NAME "My Game" AUTHOR "Me" VERSION "1.0"
#       APP mygame                        # the name passed to wk_init(); default: the target name
#       SDL_LIBS ttf mixer image          # optional extras besides SDL2 itself
#       CONTENT ${CMAKE_SOURCE_DIR}/data  # optional asset folder
#       CONTENT_DEST assets               # optional: put it in this subfolder of the content
#       ICON icon.png                     # optional, 128x128 (Aroma .wuhb)
#       HBL_ICON hbl-icon.png)            # optional, 256x96 (old Homebrew Launcher)
#
# Desktop build: links SDL2 and points wk_data_path() at CONTENT.
# Wii U build (powerpc-eabi-cmake): also produces
#   <target>.rpx, <target>.wuhb   and   sdcard/wiiu/apps/<target>/  (copy to SD).

set(WIIUKIT_DIR ${CMAKE_CURRENT_LIST_DIR})

function(wiiukit_setup target)
    cmake_parse_arguments(PARSE_ARGV 1 WK "" "NAME;APP;AUTHOR;VERSION;CONTENT;CONTENT_DEST;ICON;HBL_ICON" "SDL_LIBS")
    if(NOT WK_APP)
        set(WK_APP ${target})
    endif()
    if(NOT WK_NAME)
        set(WK_NAME ${target})
    endif()
    if(NOT WK_AUTHOR)
        set(WK_AUTHOR "unknown")
    endif()
    if(NOT WK_VERSION)
        set(WK_VERSION "1.0")
    endif()

    target_sources(${target} PRIVATE ${WIIUKIT_DIR}/wiiukit.c ${WIIUKIT_DIR}/wiiukit_remote.c ${WIIUKIT_DIR}/wiiukit_drc.c)
    if(WIIU)
        # the GamePad's screen: wiiukit_drc.c stands between SDL and the scan buffer copy
        target_link_options(${target} PRIVATE "LINKER:--wrap=GX2CopyColorBufferToScanBuffer")
        # back to the Homebrew Launcher on HOME and on quit: wiiukit.c switches the HOME menu
        # off before ProcUI starts (SDL_Init starts it)
        target_link_options(${target} PRIVATE "LINKER:--wrap=ProcUIInitEx")
    endif()
    target_include_directories(${target} PRIVATE ${WIIUKIT_DIR})
    # remote screenshots in SDL_Renderer games (see wiiukit_remote.c)
    # C and C++ only: an assembly file cannot take a C header (Descent's PowerPC .S files)
    target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include ${WIIUKIT_DIR}/wiiukit_hooks.h>")

    # SDL2 and friends through pkg-config; static link flags carry the
    # transitive dependencies (freetype, vorbis, ...) the Wii U needs.
    find_package(PkgConfig REQUIRED)
    set(_mods sdl2)
    foreach(lib IN LISTS WK_SDL_LIBS)
        list(APPEND _mods SDL2_${lib})
    endforeach()
    list(REVERSE _mods) # dependents before sdl2 for static link order
    foreach(mod IN LISTS _mods)
        pkg_check_modules(WK_${mod} REQUIRED ${mod})
        target_include_directories(${target} PRIVATE ${WK_${mod}_INCLUDE_DIRS})
        if(WIIU)
            target_link_directories(${target} PRIVATE ${WK_${mod}_STATIC_LIBRARY_DIRS})
            target_link_libraries(${target} PRIVATE ${WK_${mod}_STATIC_LIBRARIES})
        else()
            target_link_directories(${target} PRIVATE ${WK_${mod}_LIBRARY_DIRS})
            target_link_libraries(${target} PRIVATE ${WK_${mod}_LIBRARIES})
        endif()
    endforeach()
    target_link_libraries(${target} PRIVATE z m) # zlib: PNG screenshots for the remote
    if(WIIU)
        target_include_directories(${target} PRIVATE ${DEVKITPRO}/portlibs/ppc/include) # zlib.h
    endif()

    if(WK_CONTENT)
        get_filename_component(WK_CONTENT "${WK_CONTENT}" ABSOLUTE)
    endif()

    if(NOT WIIU)
        if(WK_CONTENT AND WK_CONTENT_DEST)
            # desktop: the content root is the folder that holds CONTENT under its own name
            get_filename_component(_parent "${WK_CONTENT}" DIRECTORY)
            target_compile_definitions(${target} PRIVATE WK_CONTENT_DIR="${_parent}")
        elseif(WK_CONTENT)
            target_compile_definitions(${target} PRIVATE WK_CONTENT_DIR="${WK_CONTENT}")
        endif()
        return()
    endif()

    # 64-bit std::atomic support (no libatomic in devkitPPC); unused code is dropped by the linker
    target_sources(${target} PRIVATE ${WIIUKIT_DIR}/compat/wk_atomic64.c)

    wut_create_rpx(${target})

    # Content is staged in the build folder at configure time: the game's
    # assets plus anything the kit generates (precompiled shaders).
    set(_stage ${CMAKE_CURRENT_BINARY_DIR}/wk_content)
    file(MAKE_DIRECTORY ${_stage})
    if(WK_CONTENT)
        file(COPY ${WK_CONTENT}/ DESTINATION ${_stage}/${WK_CONTENT_DEST})
    endif()
    # wiiu-content/ next to the port's CMakeLists.txt: console-only files added to the
    # content's top folder (kit settings such as wkgl-res and wkgl-aa, port defaults)
    if(IS_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/wiiu-content)
        file(GLOB_RECURSE _wiiu_content CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/wiiu-content/*)
        file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/wiiu-content/ DESTINATION ${_stage})
    endif()
    set_target_properties(${target} PROPERTIES WK_CONTENT_STAGE ${_stage})
    file(REMOVE ${CMAKE_CURRENT_BINARY_DIR}/${target}.wuhb) # repackage on every configure
    set(WK_CONTENT ${_stage})

    set(_wuhb_args NAME "${WK_NAME}" SHORTNAME "${WK_NAME}" AUTHOR "${WK_AUTHOR}" CONTENT "${_stage}")
    if(WK_ICON)
        list(APPEND _wuhb_args ICON "${WK_ICON}")
    endif()
    wut_create_wuhb(${target} ${_wuhb_args})

    # SD card layout for the old Homebrew Launcher (Haxchi/Tiramisu era):
    # loose .rpx + meta.xml, assets next to it in content/.
    # The folder must carry the name the game passes to wk_init(): under the old launcher the
    # kit looks for assets in sd:/wiiu/apps/<that name>/content.
    set(_app ${CMAKE_CURRENT_BINARY_DIR}/sdcard/wiiu/apps/${WK_APP})
    string(TIMESTAMP _date "%Y%m%d000000")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/meta.xml
"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>
<app version=\"1\">
  <name>${WK_NAME}</name>
  <coder>${WK_AUTHOR}</coder>
  <version>${WK_VERSION}</version>
  <release_date>${_date}</release_date>
  <short_description>${WK_NAME}</short_description>
  <long_description>${WK_NAME}</long_description>
</app>
")
    get_target_property(_rpx ${target} WUT_RPL)
    set(_cmds
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_app}
        COMMAND ${CMAKE_COMMAND} -E copy ${_rpx} ${_app}/${target}.rpx
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/meta.xml ${_app}/meta.xml)
    if(WK_CONTENT)
        list(APPEND _cmds COMMAND ${CMAKE_COMMAND} -E copy_directory ${WK_CONTENT} ${_app}/content)
    endif()
    if(WK_HBL_ICON)
        get_filename_component(WK_HBL_ICON "${WK_HBL_ICON}" ABSOLUTE)
        list(APPEND _cmds COMMAND ${CMAKE_COMMAND} -E copy ${WK_HBL_ICON} ${_app}/icon.png)
    endif()
    add_custom_target(${target}_sdcard ALL ${_cmds}
        DEPENDS ${target}
        COMMENT "Staging sdcard/wiiu/apps/${WK_APP}")
endfunction()

# Optional: replaces the C library's sqrt/sqrtf/hypot/hypotf, which are very
# slow on this CPU (439 ns a call against 70 on a real console), with ones built
# on the frsqrte instruction. Results can differ from the library's in the last
# bit, so leave it out of games that must match a desktop peer bit for bit.
# Does nothing on desktop builds.
function(wiiukit_fast_sqrt target)
    if(WIIU)
        target_sources(${target} PRIVATE ${WIIUKIT_DIR}/compat/wk_fastsqrt.c)
    endif()
endfunction()

# OpenGL ES 3.0 for a target. Desktop: the system's GLESv2. Wii U: wkgl, the
# kit's GLES-on-GX2 layer (kit/gl), with CafeGLSL compiling the game's GLSL.
# Every source of the target gets wkgl_sdl.h force-included, which redirects
# SDL_CreateWindow / SDL_GL_* to wkgl; no game source changes are needed.
function(wiiukit_use_gl target)
    if(NOT WIIU)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(WK_GLES REQUIRED glesv2)
        target_include_directories(${target} PRIVATE ${WK_GLES_INCLUDE_DIRS})
        target_link_libraries(${target} PRIVATE ${WK_GLES_LIBRARIES})
        return()
    endif()
    target_sources(${target} PRIVATE ${WIIUKIT_DIR}/gl/wkgl.cpp)
    target_include_directories(${target} PRIVATE ${WIIUKIT_DIR}/gl/include ${WIIUKIT_DIR}/gl)
    target_compile_options(${target} PRIVATE "SHELL:-include ${WIIUKIT_DIR}/gl/wkgl_sdl.h")
endfunction()

# Compile a target's GLSL shaders for the Wii U at configure time. Call after
# wiiukit_setup. SOURCES are C++ files holding the shaders as raw string
# literals (`VS_x = R"(...)"`); every VS_x is paired with FS_x unless PAIRS
# (VS_NAME:FS_NAME ...) says otherwise. FILE_PAIRS takes a.vert:b.frag files.
# The results go into the target's content as shaders/<hash>.gsh, where wkgl
# finds them when the game links the same source text.
function(wiiukit_gl_shaders target)
    if(NOT WIIU)
        return()
    endif()
    cmake_parse_arguments(PARSE_ARGV 1 WKS "" "" "SOURCES;PAIRS;FILE_PAIRS")
    get_target_property(_stage ${target} WK_CONTENT_STAGE)
    if(NOT _stage)
        message(FATAL_ERROR "wiiukit_gl_shaders: call wiiukit_setup(${target} ...) first")
    endif()
    set(_compiler ${WIIUKIT_DIR}/../tools/cafeglsl/linux-x86_64/bin/glslcompiler)
    if(NOT EXISTS ${_compiler})
        message(FATAL_ERROR "CafeGLSL compiler not found at ${_compiler} (see README: OpenGL)")
    endif()
    set(_args)
    foreach(p IN LISTS WKS_PAIRS)
        list(APPEND _args --pair ${p})
    endforeach()
    foreach(p IN LISTS WKS_FILE_PAIRS)
        list(APPEND _args --file-pair ${p})
    endforeach()
    # shaders/<hash>.vert + .frag next to the CMakeLists.txt: sources a game composes at run
    # time, as collected by `wiiu collect-shaders` from what wkgl dumped
    file(GLOB _dumped CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert)
    foreach(v IN LISTS _dumped)
        string(REGEX REPLACE "\\.vert$" ".frag" f "${v}")
        if(EXISTS ${f})
            list(APPEND _args --file-pair ${v}:${f})
        endif()
    endforeach()
    # debugging: shader-override/NAME.frag (or .vert) next to the CMakeLists.txt is compiled in
    # place of the literal NAME, under the original's hash
    if(IS_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/shader-override)
        list(APPEND _args --override ${CMAKE_CURRENT_SOURCE_DIR}/shader-override)
    endif()
    file(REMOVE_RECURSE ${_stage}/shaders)
    execute_process(
        COMMAND python3 ${WIIUKIT_DIR}/gl/wkgl_shaders.py --compiler ${_compiler} --out ${_stage}/shaders ${_args} ${WKS_SOURCES}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "wiiukit_gl_shaders: shader compilation failed")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${WKS_SOURCES})
endfunction()
