/* wiiukit: a small layer that lets an SDL2 game build for desktop and Wii U
 * from the same sources. Every function works on both; on desktop most are
 * thin or no-ops. */
#ifndef WIIUKIT_H
#define WIIUKIT_H

#include <SDL2/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call once, before or after SDL_Init. app_name names the SD card folder
 * (sd:/wiiu/apps/<app_name>/) used for saves and, under the old Homebrew
 * Launcher, for assets. Starts UDP logging on Wii U. */
void wk_init(const char *app_name);
void wk_shutdown(void);

/* printf-style log. Wii U: UDP broadcast on port 4405 (listen with
 * `nc -ul 4405`) and the system log (visible in Cemu). Desktop: stderr. */
void wk_log(const char *fmt, ...);
/* Also hand every wk_log line to fn (any thread: the remote logs from its own). */
void wk_set_log_listener(void (*fn)(const char *line));

/* Path of a read-only asset, e.g. wk_data_path("sfx/drop.wav").
 * Wii U: inside the .wuhb bundle if present, else sd:/wiiu/apps/<app>/content/.
 * Desktop: $WK_DATA_DIR, else the content dir set at build time.
 * Returns a pointer to one of four rotating static buffers. */
const char *wk_data_path(const char *rel);

/* Path of a writable file (saves, hi-scores, config).
 * Wii U: sd:/wiiu/apps/<app>/save/<rel>. Desktop: SDL_GetPrefPath.
 * The directory is created on first use. */
const char *wk_save_path(const char *rel);

/* Pad-as-keyboard: controller buttons are re-sent as SDL_KEYDOWN/SDL_KEYUP
 * events, so a keyboard-driven game needs no input changes. The state that
 * SDL_GetKeyboardState() returns is updated too. */
typedef struct {
    SDL_GameControllerButton button;
    SDL_Keycode key;
} WkKeyMap;

/* map == NULL uses the default: d-pad and left stick -> arrows, A -> Return,
 * B -> Escape, X -> Space, Y -> Z, L/R -> A/S, Plus -> P, Minus -> Tab.
 * stick_as_arrows also turns the left stick into arrow keys. */
void wk_pad_as_keyboard(const WkKeyMap *map, int count, int stick_as_arrows);

/* Any-pad mode, for games that open one controller (usually index 0) and read
 * only that one. On the Wii U index 0 is always the GamePad, so a Pro
 * Controller or Wii Remote would be ignored. After wk_pads_any(), every
 * controller is opened as it appears (so their button events all arrive), and
 * the drop-ins below answer for whichever controller is being used: the
 * strongest axis value, any pressed button. Redirect a game's calls with
 * -include wiiukit_pads.h. Works on desktop too. */
void wk_pads_any(void);
Sint16 wk_SDL_GameControllerGetAxis(SDL_GameController *pad, SDL_GameControllerAxis axis);
Uint8 wk_SDL_GameControllerGetButton(SDL_GameController *pad, SDL_GameControllerButton button);

/* Drop-in for SDL_CreateWindowAndRenderer. On Wii U it opens the 1280x720 TV
 * and scales the requested size into it (letterboxed); on desktop it is the
 * plain SDL call. A game can be redirected to it without source changes by
 * compiling with -DSDL_CreateWindowAndRenderer=wk_create_window_and_renderer
 * -include wiiukit.h. */
int wk_create_window_and_renderer(int width, int height, Uint32 window_flags,
                                  SDL_Window **window, SDL_Renderer **renderer);

/* Drop-ins for SDL_GetBasePath / SDL_GetPrefPath, for games that build their
 * asset and save paths from those. Both return an SDL_malloc'ed string ending
 * in '/': the content root and the save folder. Include wiiukit_paths.h (or
 * pass it with -include) to redirect a game's calls. */
char *wk_SDL_GetBasePath(void);
char *wk_SDL_GetPrefPath(const char *org, const char *app);

/* Drop-in for SDL_ConvertSurfaceFormat for code that asks for a packed 32-bit
 * format (SDL_PIXELFORMAT_ABGR8888 and friends) and then reads the pixels as
 * bytes assuming a little-endian machine ("alpha is byte 3"). On the big-endian
 * Wii U it converts to the format with that same byte layout instead. The real
 * fix is for the game to ask for SDL_PIXELFORMAT_RGBA32 etc. Redirect with
 * -DSDL_ConvertSurfaceFormat=wk_SDL_ConvertSurfaceFormat_bytes. */
SDL_Surface *wk_SDL_ConvertSurfaceFormat_bytes(SDL_Surface *src, Uint32 format, Uint32 flags);

/* Drop-in for SDL_CreateTexture. On Wii U, render-target textures are created
 * in the renderer's native format, because other formats (ARGB8888 among
 * them) show rotated colour channels when used as targets. Redirect a game
 * with -DSDL_CreateTexture=wk_create_texture -include wiiukit.h. */
SDL_Texture *wk_create_texture(SDL_Renderer *renderer, Uint32 format, int access, int w, int h);

/* For games that open their window and renderer separately and size the
 * window themselves (to their own resolution, a scaler's size...): on the
 * Wii U the window is always the TV's 1280x720, and resizing it does nothing,
 * so the game's letterboxing code sees the real screen. Redirect with
 * -DSDL_CreateWindow=wk_create_window -DSDL_SetWindowSize=wk_set_window_size
 * -include wiiukit.h. */
SDL_Window *wk_create_window(const char *title, int x, int y, int w, int h, Uint32 flags);
void wk_set_window_size(SDL_Window *window, int w, int h);

/* Remote control for testing (kit/wiiukit_remote.c, PC side kit/remote.py).
 * wk_init starts it when switched on; renderers call the capture pair. */
void wk_remote_start(const char *app);
void wk_remote_stop(void);
void wk_remote_log(const char *line);
int wk_remote_capture_wanted(void); /* max width asked for, or 0 */
void wk_remote_capture_submit(const unsigned char *rgba, int w, int h, int pitch);
int wk_remote_button(SDL_GameControllerButton b);
Sint16 wk_remote_axis(SDL_GameControllerAxis a);
/* A named switch set from the PC with `remote set NAME VALUE` (0 until set). Lets kit
 * code and games offer measuring and debugging modes without a rebuild. */
int wk_remote_knob(const char *name);

/* ---- the GamePad's screen and touchscreen (wiiukit_drc.c) ----
 * Normally the GamePad mirrors the TV. A game can show its own picture there instead:
 * wk_drc_begin gives a buffer of w x h pixels (pitch in pixels, format WK_DRC_RGBA), the
 * copy to the GamePad scales it to 854x480; wk_drc_end shows it from the next frame on;
 * wk_drc_mirror goes back to the TV picture. Fails on the desktop (no second screen). */
#define WK_DRC_RGBA(r, g, b) (((uint32_t)(r) << 24) | ((uint32_t)(g) << 16) | ((uint32_t)(b) << 8) | 0xffu)
int wk_drc_begin(int w, int h, uint32_t **pixels, int *pitch);
void wk_drc_end(void);
void wk_drc_mirror(void);
int wk_drc_showing_own(void);
/* The touchscreen, from SDL's finger events: each new touch once (x, y in 0..1 of the
 * GamePad screen), and the finger's position while it stays down. */
int wk_touch_pressed(float *x, float *y);
int wk_touch_held(float *x, float *y);
void wk_drc_init(void);
void wk_SDL_RenderPresent(SDL_Renderer *r);
void wk_SDL_CloseAudioDevice(SDL_AudioDeviceID dev);
void wk_SDL_CloseAudio(void);
SDL_AudioDeviceID wk_SDL_OpenAudioDevice(const char *device, int iscapture, const SDL_AudioSpec *desired,
                                         SDL_AudioSpec *obtained, int allowed_changes);
int wk_SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained);
void wk_SDL_Quit(void);
/* 1 once the game has been asked to quit (its log lines then also go to the SD card). */
int wk_exiting(void);

#ifdef __cplusplus
}
#endif
#endif
