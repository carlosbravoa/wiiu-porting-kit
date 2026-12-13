# Wii U porting kit for SDL2 games

A kit for bringing existing SDL2 desktop games (C or C++, CMake) to the
Nintendo Wii U as homebrew, in most cases without changing the game's own
source. It grew out of porting five games and holds what those ports needed:

- **A platform layer** (`kit/`): paths, controllers, the HOME button, audio and
  video quirks, so the same sources still build on desktop.
- **wkgl** (`kit/gl/`): a subset of OpenGL ES 3.0 on top of the console's GX2
  graphics API. The Wii U has no OpenGL; with wkgl a GLES3 game runs as is.
- **The GamePad's screen and touch** as a second display a game can draw on.
- **A remote** for testing on a real console from a PC: press buttons, take
  screenshots, read the log, install builds over the network.
- **An SD Installer app** (`installer/`) that receives builds on the console,
  so the SD card never leaves it.
- **A test loop in the Cemu emulator** with automatic screenshots.
- **Port recipes** (`ports/`) for the games below, as working examples.

It builds on devkitPro's devkitPPC, [wut](https://github.com/devkitPro/wut) and
the Wii U port of SDL2. Everything was tested on a real Wii U running Haxchi
with the Homebrew Launcher, and in Cemu. Aroma bundles (`.wuhb`) are built too
but have not been tried on a console running Aroma.

## What has been ported with it

| Game | Kind | State on a real console |
|---|---|---|
| Quabricks | SDL_Renderer, 2D | Plays at full speed |
| OpenTyrian2000 | SDL_Renderer, 2D, source unmodified | Plays at full speed |
| Descent | Software 3D renderer (from a Wii port) | 60 fps, with a live automap and touch keyboard on the GamePad |
| Pastel Taxi | OpenGL ES 3.0 through wkgl | About 33 fps at 720p with 2x MSAA |
| Low Poly Race | OpenGL ES 3.0 through wkgl | 38 to 60 fps at 720p with 2x MSAA, as an adaptation in its own fork with cut-down shaders |

Details for each are under [Ports](#ports).

## Setup

You need Linux, CMake, Python 3 and devkitPro with the Wii U packages
(`wiiu-dev`, `wiiu-sdl2` and the SDL2 add-ons a game uses: `wiiu-sdl2_mixer`,
`wiiu-sdl2_ttf`, `wiiu-sdl2_image`). With `$DEVKITPRO` set, `./wiiu build` runs
natively. Without it, the script builds inside a sandbox VM made from the
`devkitpro/devkitppc` image with [fcvm](https://github.com/carlosbravoa/fcvm); adapt the `run` function in
`wiiu` if you use Docker instead.

Not in git, fetched or built separately:

- **CafeGLSL** (OpenGL games only): from
  https://github.com/Exzap/CafeGLSL/releases/tag/v1.0.0-rc1 unpack
  `cafeglsl-1.0.0-rc1-linux-x86_64.tar.xz` into `tools/cafeglsl/linux-x86_64/`
  and `cafeglsl-1.0.0-rc1-wiiu-ppc.tar.xz` into `tools/cafeglsl/wiiu-ppc/`
  (both with `--strip-components=1`).
- **Cemu** (optional, for testing without a console): `git clone
  https://github.com/cemu-project/Cemu` into `Cemu/`, check out commit
  `1baf219c` (newer `main` crashed in its buffer cache), apply
  `kit/cemu-autoshot.patch` and build per its BUILD.md. The official AppImage
  did not start homebrew on Ubuntu 26.04.
- **Game data** for the ports that need it (see each port).

## Quick start

    ./wiiu new mygame          # copy template/ to ./mygame
    ./wiiu build mygame        # -> mygame/build-wiiu/
    ./wiiu run mygame          # in Cemu
    ./wiiu install mygame 192.168.1.50   # onto the console (SD Installer running)

`build` works on any CMake project folder, not only ones inside this one.

| Build output | For |
|---|---|
| `sdcard/wiiu/apps/NAME/` | Homebrew Launcher (Haxchi, Tiramisu): copy the folder to the SD card, or use `./wiiu install`. Assets sit in `content/`. |
| `NAME.wuhb` | Aroma: copy to `sd:/wiiu/apps/`. Assets are inside the bundle. |
| `NAME.rpx` | Cemu, or `./wiiu send` (runs once from memory). |

All commands (`./wiiu` with no arguments lists them):

| Command | Does |
|---|---|
| `new NAME` | Copy the template to `./NAME` |
| `build DIR [target]` | Cross-compile a CMake project into `DIR/build-wiiu` |
| `run DIR` | Launch the build in Cemu |
| `shots DIR [SECS] [EVERY]` | Run in Cemu, save a screenshot every few seconds to `shots/`, stop |
| `install DIR [IP]` | Copy the build to the console's SD card over the network |
| `send FILE.rpx IP` | Start a build on the console without writing the card |
| `remote "CMD; CMD"` | Drive a running game (see [Remote](#remote-control)) |
| `log` | Print the console's log (UDP 4405) |
| `sdcard [--aroma] [--remote] [DIR...]` | Gather builds into `./sdcard/` to copy by hand |
| `collect-shaders DIR APP` | Fetch shader text a GL game composed at run time |
| `shell` | A shell inside the build environment |

## Porting a game

The aim is a port that compiles the game's sources from its own repository
untouched. A port is a folder `ports/NAME/` with:

- `CMakeLists.txt`: lists the game's sources and calls the kit.
- `port_main.c`: sets paths and the button map, then calls the game's `main`,
  renamed with a compile definition.
- `wiiu.mounts`: the game's folder, so the build VM can read it.
- Optional `wiiu-content/`: console-only files added to the game's assets.

`ports/opentyrian` is the smallest complete example. The steps:

1. In CMake, include `kit/wiiukit.cmake` and call

       wiiukit_setup(target NAME "My Game" AUTHOR "Me" VERSION "1.0"
           SDL_LIBS ttf mixer image      # extras besides SDL2
           CONTENT ${GAME_DIR}/data      # asset folder
           HBL_ICON hbl-icon.png)        # 256x96 launcher picture

2. Call `wk_init("name")` at start and `wk_shutdown()` at exit.
3. Asset paths go through `wk_data_path("rel/path")`, saves and settings
   through `wk_save_path("file")`. For an unmodified game, `kit/wiiukit_paths.h`
   redirects `SDL_GetBasePath` / `SDL_GetPrefPath` instead.
4. Keyboard-only game: `wk_pad_as_keyboard(NULL, 0, 1)` after `SDL_Init` turns
   buttons into key events (default map in `kit/wiiukit.h`).
5. Game with its own controller code that opens controller 0 only: call
   `wk_pads_any()` and force-include `kit/wiiukit_pads.h`, or a Pro Controller
   is ignored (index 0 is always the GamePad).
6. Handle `SDL_QUIT` and return from `main`; the HOME button needs it.
7. Launcher picture: `kit/hbl_icon.py ART.png "Name" hbl-icon.png --sub "small line"`
   makes the 256x96 image from square art.

What the kit does by itself, through a header force-included into the game's
sources and a few linker wraps:

- **HOME and quitting under the Homebrew Launcher** go straight back to the
  launcher, like other homebrew, not to the Wii U menu. Under Aroma and Cemu
  the normal HOME menu stays.
- **Games that quit with `exit()`** shut down cleanly instead of hanging.
- **Audio buffers under 1024 frames** are raised to 1024 (see Platform notes).
- **The remote** hooks the frame presentation for screenshots.

## Remote control

With an empty file `wiiu/wiiukit-remote` on the SD card (`./wiiu sdcard
--remote` adds it), every kit game can be driven from a PC on the same network.
It works the same against Cemu and desktop builds.

    ./wiiu remote find                                 # finds the console, remembers its address
    ./wiiu remote "press a; wait 1500; shot"           # PNG into shots/
    ./wiiu remote "axis zr 1; wait 2000; axis zr 0; log"
    ./wiiu remote "finger 400 200; drag 200 240 600 240"   # GamePad touchscreen

Commands in one call are joined with `;` in a single quoted string.
`./wiiu remote help` lists them all: buttons, sticks, keys, touch, screenshots,
the log, reading and writing files on the card, named switches a game exposes
(`set NAME VALUE`, read in the game with `wk_remote_knob`), and `quit`. Delete
the file to turn the remote off.

### Installing over the network

`installer/` is the **SD Installer** app. It keeps the remote on with no file
needed on the card, shows the console's address and each file as it arrives.
Start it from the Homebrew Launcher, then:

    ./wiiu build ports/opentyrian
    ./wiiu install ports/opentyrian 192.168.1.50

`install` sends the built `sdcard/wiiu/apps/*` tree, only the files changed
since the last install to that address. Any running kit game with the remote on
accepts it as well. First time on a card:
`./wiiu send installer/build-wiiu/installer.rpx IP`, then `./wiiu install installer IP`.

A test cycle with no hands on the console: `./wiiu install DIR IP` over the
running game, `./wiiu remote quit` (back to the Homebrew Launcher), wait about
12 s, `./wiiu send DIR/build-wiiu/NAME.rpx IP` to start the new build.

## The GamePad's screen

By default the GamePad mirrors the TV. A game can show its own 854x480 picture
there with `wk_drc_begin` / `wk_drc_end`, and go back with `wk_drc_mirror`
(`kit/wiiukit.h`). The kit stands between SDL and the copy to the GamePad's
scan buffer, so this works for SDL_Renderer and OpenGL games alike. Touches
come as `wk_touch_pressed` / `wk_touch_held`.

Descent uses it for a live automap with a zoom slider and drag-to-rotate, and
for a touch keyboard.

Converting a full picture for the GamePad costs several milliseconds on the
console; do it on a second thread if the game is near its frame budget.

## OpenGL ES games

`kit/gl/wkgl.cpp` implements the part of OpenGL ES 3.0 that the ported games
use, on GX2. Shaders are compiled at build time by CafeGLSL and found at run
time by a hash of the GLSL source text.

    wiiukit_use_gl(target)                         # GLESv2 on desktop, wkgl on Wii U
    wiiukit_gl_shaders(target SOURCES render.cpp)  # VS_x / FS_x raw string literals

Shader text a game composes at run time is dumped by wkgl to the app's save
folder; `./wiiu collect-shaders ports/NAME APP` moves it into
`ports/NAME/shaders/`, where the next build compiles it.

**Covered:** programs and loose uniforms, VAOs and VBOs, instancing, indexed
draws, RGBA8 / R8 / depth textures, mipmaps (`glGenerateMipmap` on uploaded
textures), shadow samplers, framebuffer objects, and the usual raster state
including per-channel colour masks, blend equations and separate blend
functions. Anything else is missing until a game needs it: a missing function
fails at link time, and unsupported formats are logged.

**Tests:** `gltests/` holds small plain-GLES3 programs. Each builds for desktop
and for the Wii U, so a wkgl picture can be compared with the real thing.

**Settings**, as files in the app's content (a port puts them in
`wiiu-content/`):

| File | Effect |
|---|---|
| `wkgl-res` holding a height (`720`, `900`) | Draw at that height and scale up. Default is the TV's resolution, which is 1080p if the console is set to it and much slower. |
| `wkgl-aa` holding `2` or `4` | MSAA samples |
| `wkgl-verbose` (empty) | Log each program's uniform layout and first-draw values |

`ports/NAME/shader-override/NAME.frag|.vert` is compiled in place of the game's
shader of that name, for showing intermediate values while debugging.
`remote set stats 1` logs draws, vertices and GPU time every 5 s.

## What the console can afford

Measured on a real Wii U:

- **Pixel shaders are the GPU budget.** One game's full lighting shader cost
  over 20 ms a frame at 720p; a cut-down one 9 to 13 ms. A `discard` alone cost
  about 4 ms. The vertex shader was not the cost.
- **Square roots are slow.** The CPU has no square-root instruction and the C
  library's `sqrt()` takes 439 ns a call. One line swaps in versions built on
  the `frsqrte` instruction (70 ns):

      wiiukit_fast_sqrt(target)      # sqrt, sqrtf, hypot, hypotf; nothing on desktop

  Results are within one unit in the last place, not always identical to the
  library's, so leave it out of a game that must stay bit for bit in step with
  a desktop peer.
- **Other maths, for scale:** `sin` / `cos` 120 ns, `atan2` 136, `exp` 154,
  `pow` 418, a division 25, a multiply-add 5.
- **Small writes into a vertex buffer already drawn this frame** copy the whole
  buffer. Batch them into one upload a frame.
- **One core is about ten times slower than a core of a current PC** on C++
  with double maths. That is a fair first budget from PC timings, but measure
  each optimisation on the console: several that a PC profile pointed at gave
  nothing there.
- **Loading.** Ship the results of expensive start-up generation as files made
  on the PC (big-endian, read straight into place); the SD card reads at about
  15 MB/s. For long loads, work on a thread and redraw from the main thread.
- **Cemu's timings mislead.** It overstated the library `sqrt` about seven
  times. Take timings on hardware; `./wiiu log` shows a game's `SDL_Log` lines
  live.

## Platform notes

- Big-endian 32-bit PowerPC: check binary file loaders and save formats.
- The TV is 1280x720 (or 1080p), the GamePad 854x480. One SDL window is
  mirrored to both.
- GamePad touch arrives as SDL touch events and as emulated mouse events.
- Render-target textures created as ARGB8888 show rotated colour channels.
  Create them through `wk_create_texture`.
- Audio is 48 kHz natively. A device opened with buffers under 1024 frames gets
  its callback too seldom and loses half the sound (a constant buzz over the
  real sound). The kit raises smaller requests to 1024 and logs it; define
  `WK_AUDIO_KEEP_SAMPLES` for a game whose callback cannot take a larger buffer.
- `thread_local` does not link. `OSSetThreadSpecific` gives each thread its own
  slot instead. Do not key per-thread data on `OSGetCoreId()`, and do not wait
  in a loop for a thread to arrive on a core after `OSSetThreadAffinity`; that
  froze the console now and then. Three busy workers, one pinned to each core,
  hung it outright; one worker on core 0 and a helper on core 2, with the main
  thread left free, was stable. Threads running heavy C++ want a 4 MB stack.
- Converting a huge float to `int` gives `INT_MAX` on PowerPC where x86 gives
  `INT_MIN`, so a stray value a PC build hides can crash here. A
  `std::set_terminate` handler in `port_main` that logs the exception's
  `what()` before `abort()` makes such crashes findable.
- The console has no IPv6. `kit/compat/` holds stand-ins for it and for
  `getifaddrs`, and 64-bit atomics (linked automatically).

## Emulator

`./wiiu run mygame` launches the build in Cemu (`Cemu/bin/Cemu_release`;
override with `CEMU=/path`). Its emulated SD card is
`~/.local/share/Cemu/sdcard/`. Map a keyboard or controller to the emulated
GamePad under Options > Input settings first.

`./wiiu shots mygame 20 3` runs it for 20 seconds, saves the TV picture every
3 seconds to `shots/` and stops. This relies on `kit/cemu-autoshot.patch`
(`CEMU_AUTOSHOT`, `CEMU_AUTOSHOT_DIR`), since a Wayland desktop does not let
other programs take screenshots. With `CEMU_AUTOSHOT_DRC=1` the patch makes
Cemu show and capture the GamePad's picture, including one a game draws itself,
which stock Cemu cannot display.

Cemu is a good first check, not proof: it forgives cache-flush and timing
mistakes the console does not, and it draws some valid shaders wrongly.

## Ports

Each port expects the game's repository next to this one (`../NAME`); the path
is the `GAME_DIR` cache variable in its `CMakeLists.txt`.

- **`ports/quabricks`**: Quabricks, from `../sdl2-tetris`. D-pad move and soft
  drop, Up or R hard drop, A/B rotate, X/Y/L hold, Plus = Enter, Minus = Esc.
- **`ports/opentyrian`**: [OpenTyrian2000](https://github.com/KScl/opentyrian2000),
  unmodified. Needs the Tyrian 2000 freeware data unzipped into
  `ports/opentyrian/data/` (camanis.net/tyrian/tyrian2000.zip). A fire, X/Y rear
  weapon mode, L/R sidekicks, B or Plus menu, Minus pause.
- **`ports/city-taxi`**: Pastel Taxi, from the Wii U fork
  `../low-poly-city-taxi-wiiu`, OpenGL ES through wkgl, using the game's own
  gamepad support.
- **`ports/race`**: Low Poly Race, from the Wii U fork `../low-poly-race-wiiu`.
  An adaptation, not a faithful port: the full game is too heavy for the
  console, so the fork cuts shaders and precomputes track data. All 45 tracks
  run with 10 cars. No online play. The fork's `wiiu/NOTES.md` has the details.
- **`ports/descent`**: Descent, described below.

### Descent: an example of a retro PC game

The source is the Wii port by tueidj, in the fork `../descent-wiiu` (branch
`wiiu`). The fork's `wiiu/` folder replaces the Wii's libogc with SDL2; the
game's software renderer and PowerPC assembly build unchanged. It shows what a
port of this kind tends to need:

- **Data.** Registered v1.4a/1.5 `descent.hog` and `descent.pig` in
  `ports/descent/data/` (not committed). From a v1.0 copy, run the DESC14A
  patch in DOSBox-X. At run time the data is also found in
  `sd:/wiiu/apps/descent/`, for a release without data.
- **Saves.** Pilots, saved games and `descent.cfg` go to
  `sd:/wiiu/apps/descent/save/`.
- **Music.** The game's HMP/HMQ songs play on libADLMIDI (a software OPL3),
  with the instrument bank each song names. It takes 2 to 3% of a core on its
  own thread.
- **Controls.** The GamePad, twin-stick by default: left stick throttle and
  slide, right stick turn and pitch, ZR/R fire, L/ZL slide up and down, d-pad
  flare/bomb/bank, X/Y cycle weapons, B rear view, Minus automap, Plus menu.
- **GamePad screen.** A tap on the mirrored picture shows the automap live.
  Tabs switch between TV, MAP and KEYS, a touch keyboard for pilot names,
  saved-game names and cheats.
- **Renderer.** The perspective texture mapper runs in floating point; the
  original 16.16 fixed-point one tore large floors at 640 wide.
- **Licence.** Parallax's source licence is non-commercial only, and the game
  data is not free. Publish the engine without data.

## Licence

The kit is under the MIT licence (see `LICENSE`). A few files in this
repository are not the kit's own and keep their terms:

- `kit/gl/include/`: OpenGL ES and KHR headers, (c) The Khronos Group, MIT.
- `installer/font/`: DejaVu fonts, under `installer/font/LICENSE-DejaVu.txt`.
- `kit/cemu-autoshot.patch`: a change to Cemu's source, under Cemu's licence,
  MPL-2.0.
- `ports/*/hbl-icon.png`, `ports/*/shaders/` and other game-derived files in
  `ports/`: these belong to each game and follow that game's licence, as do
  the games themselves, which are not part of this repository.

Programs built with the kit link wut and the Wii U port of SDL2 (both zlib
licence). CafeGLSL, devkitPro and Cemu are downloaded separately under their
own licences.
