# Wii U porting kit for SDL2 games

Cross-compiles an SDL2 game (C or C++, CMake) for the Wii U using devkitPro's
devkitPPC + wut + the official SDL2 port, with a small layer (`kit/`) that
hides the platform differences so the same sources still build on desktop.

## Setup after a fresh clone

Not in git, and fetched or built separately:

- `tools/cafeglsl/`: the CafeGLSL 1.0.0-rc1 release. From
  https://github.com/Exzap/CafeGLSL/releases/tag/v1.0.0-rc1 unpack
  `cafeglsl-1.0.0-rc1-linux-x86_64.tar.xz` into `tools/cafeglsl/linux-x86_64/`
  and `cafeglsl-1.0.0-rc1-wiiu-ppc.tar.xz` into `tools/cafeglsl/wiiu-ppc/`
  (both `--strip-components=1`). Needed for OpenGL games only.
- `Cemu/`: `git clone https://github.com/cemu-project/Cemu`, check out commit
  `1baf219c` (newer `main` crashed in its buffer cache), apply
  `kit/cemu-autoshot.patch` (automatic screenshots for `./wiiu shots`, audio
  logging), and build per its BUILD.md. The official AppImage does not work on
  Ubuntu 26.04.
- The build VM `wiiu-build` (fcvm, image `devkitpro/devkitppc`) is created by
  `./wiiu build` on first use, unless devkitPro is installed natively.

## Use

    ./wiiu new mygame          # copy template/ to ./mygame
    ./wiiu build mygame        # -> mygame/build-wiiu/
    ./wiiu send mygame/build-wiiu/mygame.rpx 192.168.1.50
    ./wiiu log                 # console log over UDP 4405

`build` works on any CMake project directory, not only ones inside this folder.
It runs natively if devkitPro is installed (`$DEVKITPRO`), otherwise inside the
fcvm VM `wiiu-build` (image `devkitppc`, from `devkitpro/devkitppc`).

Build output:

| File | For |
|---|---|
| `NAME.wuhb` | Aroma: copy to `sd:/wiiu/apps/`. Assets are inside the bundle. |
| `sdcard/wiiu/apps/NAME/` | Old Homebrew Launcher (Haxchi/Tiramisu era): copy the folder to the SD card. Assets sit in `content/`. |
| `NAME.rpx` | Cemu, or `./wiiu send`. |

## Porting a game

1. Add a `CMakeLists.txt` that includes `kit/wiiukit.cmake` and calls
   `wiiukit_setup(target NAME .. AUTHOR .. SDL_LIBS ttf mixer image CONTENT data)`.
2. Call `wk_init("name")` at start and `wk_shutdown()` at exit.
3. Replace asset paths with `wk_data_path("rel/path")` and save/config paths
   with `wk_save_path("file")`.
4. Keyboard-only game: call `wk_pad_as_keyboard(NULL, 0, 1)` after `SDL_Init`;
   buttons arrive as key events (default map in `kit/wiiukit.h`).
5. Handle `SDL_QUIT` and return from `main` (the HOME button needs it). Under the
   Homebrew Launcher, HOME and quitting take the user straight back to the launcher,
   like other homebrew; the kit does this by itself (it wraps `ProcUIInitEx` to switch
   the HOME menu off and relaunches the title, the way wut's `WHBProc` does, because
   SDL alone would call `SYSLaunchMenu` and land on the Wii U menu). Elsewhere
   (Aroma, Cemu) the normal HOME menu stays.
6. The Homebrew Launcher entry image: `kit/hbl_icon.py ART.png "Name" hbl-icon.png --sub "small line"`
   makes the 256x96 picture from square art; pass it as `HBL_ICON hbl-icon.png`
   (copied into the app's folder as `icon.png`).
7. Game with its own gamepad code that opens controller 0 only: call
   `wk_pads_any()` and force-include `kit/wiiukit_pads.h`, or a Pro Controller
   is ignored (index 0 is always the GamePad).

## Remote control (testing on the console)

With an empty file `wiiu/wiiukit-remote` on the SD card (`./wiiu sdcard --remote`
adds it), every kit game can be driven from a PC on the same network:

    ./wiiu remote find
    ./wiiu remote "press a; wait 1500; shot"         # PNG into shots/
    ./wiiu remote "axis zr 1; wait 2000; axis zr 0; log"

`./wiiu remote help` lists the commands. Delete the file to turn it off.

### Installing over the network

`installer/` is the **SD Installer** app. It keeps the remote on (no file needed on
the card), shows the console's address and each file as it arrives, then "Done".
Start it from the Homebrew Launcher, then:

    ./wiiu build ports/opentyrian
    ./wiiu install ports/opentyrian 192.168.0.4

`install` sends the built `sdcard/wiiu/apps/*` tree, only files changed since the
last install to that address. Any running kit game with the remote on accepts it
as well. First time on a card:
`./wiiu send installer/build-wiiu/installer.rpx IP`, then `./wiiu install installer IP`.

A test cycle with no hands on the console: `./wiiu install DIR IP` over the
running game, `python3 kit/remote.py --host IP quit` (back to the Homebrew
Launcher), wait about 12 s, `./wiiu send DIR/build-wiiu/NAME.rpx IP` to start
the new build. A sent `.rpx` runs from memory; only `install` writes the card.

## The GamePad's screen

By default the GamePad mirrors the TV. A game can show its own picture there
(`wk_drc_begin` / `wk_drc_end` / `wk_drc_mirror` in `kit/wiiukit.h`): the kit stands
between SDL and the copy to the GamePad's scan buffer (`-Wl,--wrap=GX2CopyColorBufferToScanBuffer`,
set by `wiiukit.cmake`), so this works for SDL_Renderer and OpenGL games alike. The
touchscreen comes as `wk_touch_pressed` / `wk_touch_held` (from SDL's finger events).
Descent uses it for a live automap and a touch keyboard (`ports/descent`).

Testing: `remote finger X Y` touches the GamePad screen, `remote drag X0 Y0 X1 Y1` drags across it. Cemu cannot show a
CPU-written scan buffer on its own ("todo" in its scan-buffer copy); the kit's Cemu
patch adds `CEMU_AUTOSHOT_DRC=1`, which makes Cemu's main window show the GamePad
output and accept such buffers, so `CEMU_AUTOSHOT_DRC=1 ./wiiu shots ...` captures it.

## Platform notes

- No OpenGL. Use `SDL_Renderer`; raw GL code needs a GX2 rewrite.
- Big-endian 32-bit PowerPC: check binary file loaders and save formats.
- 1280x720 is the natural TV size; the gamepad screen is 854x480. One window
  is mirrored to both. For different content per screen create two windows
  with `SDL_WINDOW_WIIU_TV_ONLY` and `SDL_WINDOW_WIIU_GAMEPAD_ONLY`.
- Gamepad touch arrives as touch events and as emulated mouse events.
- Audio is 48 kHz natively.
- Audio buffers under 1024 frames lose half the sound on the console (the
  callback comes too seldom; heard as a constant buzz over the real sound).
  The kit raises smaller requests to 1024 and logs it; define
  `WK_AUDIO_KEEP_SAMPLES` for a game whose callback cannot take a larger buffer.
- Converting a huge float to `int` saturates to `INT_MAX` on PowerPC where x86
  gives `INT_MIN`, so a stray value a PC build hides can crash here. A
  `std::set_terminate` handler in `port_main` that logs the exception's
  `what()` before `abort()` makes such crashes findable.
- Worker threads: do not wait in a loop for a thread to arrive on a core after
  `OSSetThreadAffinity` (it froze the console now and then), and do not key
  per-thread data on `OSGetCoreId()`. `OSSetThreadSpecific` gives each thread
  its own slot, as the stand-in for `thread_local`, which does not link.

## Emulator

`./wiiu run mygame` launches the build in Cemu, built from source in `Cemu/`
(`Cemu/bin/Cemu_release`; override with `CEMU=/path`). The official AppImage
does not work on Ubuntu 26.04: it never starts the emulated program.
Cemu's emulated SD card is `~/.local/share/Cemu/sdcard/`. Map a keyboard or
controller to the emulated GamePad under Options > Input settings first.

`./wiiu shots mygame 20 3` runs it for 20 seconds, saves the TV picture every
3 seconds to `shots/` and stops. It relies on a small local change to Cemu
(`kit/cemu-autoshot.patch`: `CEMU_AUTOSHOT` / `CEMU_AUTOSHOT_DIR`), since a
Wayland desktop does not let other programs take screenshots.

Renderer quirk found this way: render-target textures created as ARGB8888
show rotated colour channels. Create them through `wk_create_texture`.

## Ports

`ports/NAME/` holds a port that compiles a game's sources from its own
repository without modifying them: a `CMakeLists.txt`, a small `port_main.c`
(paths, button map, then the game's renamed `main`), and `wiiu.mounts` listing
the game's folder so the build VM can read it.

- `ports/quabricks` — Quabricks (`../sdl2-tetris`). D-pad move/soft drop,
  Up or R hard drop, A/B rotate, X/Y/L hold, Plus = Enter, Minus = Esc.
- `ports/city-taxi` — Pastel Taxi, from the Wii U fork `../low-poly-city-taxi-wiiu`
  (branch `wiiu`), OpenGL ES via wkgl. Uses the game's own gamepad support. About
  33 fps at 720p with 2x MSAA.
- `ports/opentyrian` — OpenTyrian2000 (`../opentyrian2000`), unmodified. Needs
  the Tyrian 2000 freeware data unzipped into `ports/opentyrian/data/` (not
  committed): camanis.net/tyrian/tyrian2000.zip. A fire, X/Y rear weapon mode,
  L/R sidekicks, B or Plus menu, Minus pause.
- `ports/descent` — Descent, from the Wii port in the fork `../descent-wiiu`
  (branch `wiiu`, upstream niuus/Descent-Wii). The fork's `wiiu/` puts libogc on
  SDL2; the game's software renderer and PowerPC assembly build unchanged.
  - Data: registered v1.4a/1.5 `descent.hog` and `descent.pig` in
    `ports/descent/data/` (not committed). From a v1.0 copy, run the DESC14A
    patch in DOSBox-X (`dosbox-x -defaultconf`, `patch.exe` on a copy of the
    game folder). At run time the data is also found in `sd:/wiiu/apps/descent/`,
    for a release without data.
  - Saves: pilots, saved games and `descent.cfg` go to `sd:/wiiu/apps/descent/save/`.
  - Music: the game's HMP/HMQ songs on libADLMIDI (submodule `wiiu/libADLMIDI`,
    software OPL3), with the bank `descent.sng` gives each song, as in
    github.com/carlosbravoa/descent-hmp-player. 13% of a core on the console.
    Options > Music Player plays any song.
  - Controls: the GamePad only, using the Classic Controller's button numbers
    (ZL/ZR 6/7, stick clicks L3/R3). `+` is the menu. Default layout is twin
    stick: left stick throttle and slide, right stick turn and pitch, ZR/R
    fire, L/ZL slide up/down, d-pad flare/bomb/bank, X/Y cycle weapons,
    B rear view, `−` automap.
  - GamePad screen: a tap on the mirrored picture, or the left stick's click, shows
    the automap live; the tabs at the top switch between TV, MAP and KEYS, a touch
    keyboard for pilot names, saved-game names and cheats.
  - Renderer: the perspective texture mapper runs in floating point
    (`wiiu/tmap_float.c`); the original 16.16 one tears big floors at 640 wide.
    Live switches for testing: `remote set oldtmap 1`, `tblock N`, `cap N` (frame
    captures to `save/`), `tdump N` (mapper inputs for a PC replay).
  - Licence: Parallax's source licence is non-commercial only. Publish the
    engine without data. Before any release, rewrite the HMP converter
    (derived from GPL code) and replace the launcher image (box art).
- `ports/race` — Low Poly Race (`../low-poly-race`). Draws correctly on a real
  Wii U but runs at ~2 fps there; in Cemu its 3D world is drawn wrong (a Cemu
  fault, see the skill).
  No online play (the console has no IPv6, which the bundled ENet expects)
  and no issue reports. `-DRACE_ARGS="--ai --race 1 --press EEEE"` makes a
  self-driving test build.

## Slow maths on the console

The Wii U's CPU has no square-root instruction, and the C library's `sqrt()` is
a slow portable one: 439 ns a call on a real console. A physics step that takes
a few hundred roots per object spends milliseconds there. One line in the
port's CMake swaps in versions built on the CPU's `frsqrte` instruction (70 ns):

    wiiukit_fast_sqrt(target)      # sqrt, sqrtf, hypot, hypotf; nothing on desktop

Results are within one unit in the last place, not always identical to the
library's, so leave it out of a game that must stay bit for bit in step with a
desktop peer. For scale, on the same console: `sin`/`cos` 120 ns, `atan2` 136,
`exp` 154, `pow` 418, a division 25, a multiply-add 5. Cemu overstates the
library `sqrt` about seven times, so take such timings on hardware.

## OpenGL ES

The Wii U has no OpenGL. `kit/gl/wkgl.cpp` implements the subset of OpenGL ES
3.0 the low-poly games use on top of GX2. Shaders are compiled at build time by
CafeGLSL (`tools/cafeglsl/`, release 1.0.0-rc1 from github.com/Exzap/CafeGLSL)
and found at link time by a hash of the GLSL source text.

    wiiukit_use_gl(target)                         # GLESv2 on desktop, wkgl on Wii U
    wiiukit_gl_shaders(target SOURCES render.cpp)  # VS_x / FS_x raw string literals

Shader text a game composes at run time is dumped by wkgl to the app's save
folder; `./wiiu collect-shaders ports/NAME APP` moves it into
`ports/NAME/shaders/`, where the next build compiles it.

Covered: programs and loose uniforms, VAOs/VBOs, instancing, indexed draws,
RGBA8/R8/depth textures, mipmaps (`glGenerateMipmap` on uploaded textures),
shadow samplers, framebuffer objects, the usual raster state including
per-channel colour masks, blend equations and separate blend functions. `gltests/` holds plain GLES3 test programs to compare against
desktop. `ports/city-taxi` (Pastel Taxi) runs on it in Cemu.

Resolution: wkgl draws at the TV's resolution (1080p when the console is set
to it). An empty file `content/wkgl-720p` in the app's folder on the SD card
forces 720p, which is faster.

While a game runs on the console, `./wiiu log` on a PC on the same network
prints its log, including the game's own `SDL_Log` lines (frame times).

Debugging aids: an empty `wkgl-verbose` file in a build's content makes wkgl
log each program's uniform layout, stage wiring and first-draw values;
`ports/NAME/shader-override/NAME.frag|.vert` is compiled in place of the
game's shader of that name (same hash), for showing intermediate values.

`kit/compat/` holds what some games need to build at all: IPv6 and
`getifaddrs` stand-ins, and 64-bit atomics (linked automatically).

The full porting recipe and the list of known traps is the
`sdl-wiiu-porting` skill (`~/.claude/skills/sdl-wiiu-porting/SKILL.md`).

## Licence

The kit is under the MIT licence (see `LICENSE`). A few files in this
repository are not the kit's own and keep their terms:

- `kit/gl/include/` — OpenGL ES and KHR headers, (c) The Khronos Group, MIT.
- `installer/font/` — DejaVu fonts, under `installer/font/LICENSE-DejaVu.txt`.
- `kit/cemu-autoshot.patch` — a change to Cemu's source, under Cemu's
  licence, MPL-2.0.
- `ports/*/hbl-icon.png`, `ports/*/shaders/` and other game-derived files in
  `ports/` — these belong to each game and follow that game's licence, as do
  the games themselves, which are not part of this repository.

Programs built with the kit link wut and the Wii U port of SDL2 (both zlib
licence). CafeGLSL, devkitPro and Cemu are downloaded separately under their
own licences.
