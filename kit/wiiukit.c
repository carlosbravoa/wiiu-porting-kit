#include "wiiukit.h"

/* A port may force-include the kit's redirect headers into every source,
 * this one included. Drop the redirects here so the drop-ins below reach
 * the real SDL functions instead of calling themselves. */
#undef SDL_GetBasePath
#undef SDL_GetPrefPath
#undef SDL_GameControllerGetAxis
#undef SDL_GameControllerGetButton
#undef SDL_CreateWindowAndRenderer
#undef SDL_CreateTexture
#undef SDL_ConvertSurfaceFormat
#undef SDL_RenderPresent
#undef SDL_CloseAudioDevice
#undef SDL_OpenAudioDevice
#undef SDL_OpenAudio
#undef SDL_CloseAudio
#undef SDL_Quit

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __WIIU__
#include <whb/log.h>
#include <whb/log_cafe.h>
#include <whb/log_udp.h>
#include <coreinit/systeminfo.h>
#include <coreinit/title.h>
#include <proc_ui/procui.h>
#include <sysapp/launch.h>
#define WK_SD_ROOT "fs:/vol/external01"
#define WK_BUNDLE_CONTENT "/vol/content"
#endif

#ifndef WK_CONTENT_DIR
#define WK_CONTENT_DIR "content"
#endif

#define WK_PATH_MAX 512

static char app[64] = "wiiukit-app";
static char data_root[WK_PATH_MAX];
static char save_root[WK_PATH_MAX];
static int inited;
/* From the moment the game is asked to quit, log lines also go to a file on the SD card:
 * the network may already be gone when a closing game hangs. The next run sends the
 * file over the remote log (`wiiu remote log`) as "previous exit: ...". */
static FILE *exit_trace;
static int exiting;
int wk_exiting(void) { return exiting; }

static int dir_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void (*log_listener)(const char *line);
void wk_set_log_listener(void (*fn)(const char *line)) { log_listener = fn; }

void wk_log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
#ifdef __WIIU__
    WHBLogPrint(buf);
#else
    fprintf(stderr, "%s\n", buf);
#endif
    wk_remote_log(buf);
    if (log_listener) log_listener(buf);
    if (exit_trace) {
        fprintf(exit_trace, "%s\n", buf);
        fflush(exit_trace);
    }
}

static void start_exit_trace(void) {
    if (exiting) return;
    exiting = 1;
    exit_trace = fopen(wk_save_path("exit-trace.txt"), "w");
}

/* The trace a previous run left: shown once, then kept as exit-trace-prev.txt. */
static void report_previous_exit(void) {
    char prev[WK_PATH_MAX];
    snprintf(prev, sizeof prev, "%s", wk_save_path("exit-trace-prev.txt"));
    FILE *f = fopen(wk_save_path("exit-trace.txt"), "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        wk_log("previous exit: %s", line);
    }
    fclose(f);
    remove(prev);
    rename(wk_save_path("exit-trace.txt"), prev);
}

#ifdef __WIIU__
/* SDL_Log output, sent where wk_log goes: the system log (Cemu shows it) and UDP
 * (`./wiiu log` on a PC on the same network shows it from a real console). */
static void SDLCALL sdl_log_to_whb(void *ud, int category, SDL_LogPriority priority, const char *msg) {
    (void)ud; (void)category;
    static const char *names[] = {"", "VERBOSE", "DEBUG", "INFO", "WARN", "ERROR", "CRITICAL"};
    char line[512];
    snprintf(line, sizeof line, "SDL %s: %s", priority > 0 && priority < 7 ? names[priority] : "", msg);
    WHBLogPrint(line);
    wk_remote_log(line);
}
#endif

#ifdef __WIIU__
/* What the console tells the game, logged (HOME menu, closing). */
static int SDLCALL lifecycle_watch(void *ud, SDL_Event *e) {
    (void)ud;
    switch (e->type) {
    case SDL_QUIT: start_exit_trace(); wk_log("wiiukit: SDL_QUIT"); break;
    case SDL_APP_WILLENTERBACKGROUND: wk_log("wiiukit: will enter background"); break;
    case SDL_APP_DIDENTERBACKGROUND: wk_log("wiiukit: did enter background"); break;
    case SDL_APP_DIDENTERFOREGROUND: wk_log("wiiukit: back in foreground"); break;
    case SDL_APP_TERMINATING: wk_log("wiiukit: terminating"); break;
    default: break;
    }
    return 0;
}
#endif

#ifdef __WIIU__
/* Back to the Homebrew Launcher instead of the Wii U menu.
 *
 * The launcher runs its apps inside the Mii Maker title (or under its own id when
 * installed as a channel). An app comes straight back to it by relaunching the current
 * title; SDL's way out, SYSLaunchMenu, lands on the Wii U menu and the user has to open
 * the launcher again. Same scheme as wut's WHBProc: with the HOME menu switched off,
 * HOME arrives as a "denied" ProcUI callback and we relaunch; a game that quits by itself
 * relaunches before SDL_Quit so SDL never asks for the menu. ProcUIInitEx is wrapped at
 * link time (wiiukit.cmake) because the HOME menu must be switched off before it runs
 * and SDL_Init is what calls it. Elsewhere (Aroma, Cemu) nothing changes. */
static int from_hbl, relaunched;
static int hbl_title(uint64_t id) {
    return id == 0x0005000013374842ull    /* Homebrew Launcher channel */
        || id == 0x000500101004A000ull    /* Mii Maker JPN */
        || id == 0x000500101004A100ull    /* Mii Maker USA */
        || id == 0x000500101004A200ull;   /* Mii Maker EUR */
}
static void relaunch_hbl(const char *why) {
    if (relaunched) return;
    relaunched = 1;
    start_exit_trace();
    wk_log("wiiukit: back to the Homebrew Launcher (%s)", why);
    SYSRelaunchTitle(0, NULL);
}
static uint32_t home_denied(void *ctx) {
    (void)ctx;
    relaunch_hbl("HOME");
    return 0;
}
void __real_ProcUIInitEx(ProcUISaveCallbackEx saveCallback, void *arg);
void __wrap_ProcUIInitEx(ProcUISaveCallbackEx saveCallback, void *arg) {
    from_hbl = hbl_title(OSGetTitleID());
    if (from_hbl) OSEnableHomeButtonMenu(FALSE); /* before ProcUIInitEx (wut's proc.c) */
    __real_ProcUIInitEx(saveCallback, arg);
    if (from_hbl) ProcUIRegisterCallback(PROCUI_CALLBACK_HOME_BUTTON_DENIED, home_denied, NULL, 100);
}
/* A game quitting on its own: ask for the launcher, then pump SDL until it has seen the
 * console's answer (SDL marks ProcUI "exiting" only from its own event pump, and
 * without that mark SDL_Quit would call SYSLaunchMenu). */
static void quit_to_hbl(void) {
    if (!from_hbl || relaunched || !SDL_WasInit(SDL_INIT_VIDEO)) return;
    relaunch_hbl("quit");
    Uint32 t0 = SDL_GetTicks();
    int seen = 0;
    while (!seen && SDL_GetTicks() - t0 < 3000) {
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_QUIT) seen = 1;
        if (!seen) SDL_Delay(1);
    }
    wk_log(seen ? "wiiukit: the console is closing us" : "wiiukit: no answer from ProcUI in 3 s");
}
#endif

/* On the console a device opened with 512-frame buffers got its callback about
 * 52 times a second where 94 were needed (48 kHz float stereo, measured in one
 * game): half the sound missing, heard as a constant buzz. From 1024 frames up
 * the rate is right. So smaller requests are raised; a game whose callback
 * cannot take a larger buffer builds with WK_AUDIO_KEEP_SAMPLES defined. */
#define WK_MIN_AUDIO_SAMPLES 1024
static const SDL_AudioSpec *audio_spec(const SDL_AudioSpec *want, SDL_AudioSpec *mine) {
    if (!want || want->samples >= WK_MIN_AUDIO_SAMPLES) return want;
    *mine = *want;
    mine->samples = WK_MIN_AUDIO_SAMPLES;
    wk_log("wiiukit: audio buffer raised from %u to %u frames", (unsigned)want->samples, (unsigned)mine->samples);
    return mine;
}
SDL_AudioDeviceID wk_SDL_OpenAudioDevice(const char *device, int iscapture, const SDL_AudioSpec *desired,
                                         SDL_AudioSpec *obtained, int allowed_changes) {
    SDL_AudioSpec mine;
    return SDL_OpenAudioDevice(device, iscapture, iscapture ? desired : audio_spec(desired, &mine), obtained, allowed_changes);
}
int wk_SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained) {
    SDL_AudioSpec mine;
    const SDL_AudioSpec *use = audio_spec(desired, &mine);
    int r = SDL_OpenAudio((SDL_AudioSpec *)use, obtained);
    /* with no "obtained", SDL writes what it opened back into "desired" */
    if (r == 0 && !obtained && use != desired) { desired->samples = mine.samples; desired->size = mine.size; desired->silence = mine.silence; }
    return r;
}
void wk_SDL_CloseAudioDevice(SDL_AudioDeviceID dev) {
    wk_log("wiiukit: closing audio device %u", (unsigned)dev);
    SDL_CloseAudioDevice(dev);
    wk_log("wiiukit: audio device closed");
}
void wk_SDL_CloseAudio(void) {
    wk_log("wiiukit: closing audio");
    SDL_CloseAudio();
    wk_log("wiiukit: audio closed");
}
void wk_SDL_Quit(void) {
    static int done;
    if (done) return; /* the game's own call, then wk_shutdown's */
    done = 1;
    wk_log("wiiukit: SDL_Quit");
    /* The remote's thread first: SDL_Quit with it still running, then exit(), hung
     * OpenTyrian on the console (it quits with SDL_Quit(); exit(code)). */
    wk_remote_stop();
#ifdef __WIIU__
    quit_to_hbl();
#endif
    SDL_Quit();
#ifdef __WIIU__
    WHBLogPrint("wiiukit: SDL_Quit done");
#endif
}

void wk_init(const char *app_name) {
    if (inited) return;
    inited = 1;
#ifndef __WIIU__
    wk_drc_init();
#endif
    if (app_name && *app_name) snprintf(app, sizeof app, "%s", app_name);

#ifdef __WIIU__
    WHBLogCafeInit();
    WHBLogUdpInit();
    SDL_LogSetOutputFunction(sdl_log_to_whb, NULL);
    SDL_AddEventWatch(lifecycle_watch, NULL);
    wk_drc_init();
    if (dir_exists(WK_BUNDLE_CONTENT))
        snprintf(data_root, sizeof data_root, "%s", WK_BUNDLE_CONTENT);
    else
        snprintf(data_root, sizeof data_root, WK_SD_ROOT "/wiiu/apps/%s/content", app);
    snprintf(save_root, sizeof save_root, WK_SD_ROOT "/wiiu/apps/%s/save", app);
    mkdir(WK_SD_ROOT "/wiiu", 0777);
    mkdir(WK_SD_ROOT "/wiiu/apps", 0777);
    {
        char appdir[WK_PATH_MAX];
        snprintf(appdir, sizeof appdir, WK_SD_ROOT "/wiiu/apps/%s", app);
        mkdir(appdir, 0777);
    }
    mkdir(save_root, 0777);
#else
    const char *env = SDL_getenv("WK_DATA_DIR");
    snprintf(data_root, sizeof data_root, "%s", env && *env ? env : WK_CONTENT_DIR);
    char *pref = SDL_GetPrefPath("wiiukit", app); /* creates the directory */
    if (pref) {
        size_t n = strlen(pref);
        if (n && (pref[n - 1] == '/' || pref[n - 1] == '\\')) pref[n - 1] = 0;
        snprintf(save_root, sizeof save_root, "%s", pref);
        SDL_free(pref);
    } else {
        snprintf(save_root, sizeof save_root, ".");
    }
#endif
    wk_log("wiiukit: app=%s data=%s save=%s", app, data_root, save_root);
#ifdef __WIIU__
    {
        uint64_t id = OSGetTitleID();
        wk_log("wiiukit: title %08x-%08x%s", (unsigned)(id >> 32), (unsigned)id,
               hbl_title(id) ? " (Homebrew Launcher: HOME and quit go back to it)" : "");
    }
#endif
    /* Games that end with exit() (OpenTyrian on quit and on HOME) never return to the
     * port's main: shut down from here, so the console is still handed back. */
    atexit(wk_shutdown);
    wk_remote_start(app);
    report_previous_exit();
}

void wk_shutdown(void) {
    if (!inited) return;
    inited = 0;
#ifndef __WIIU__
    wk_remote_stop();
#endif
#ifdef __WIIU__
    /* SDL_Quit hands the console back cleanly (ProcUI). A game that returns from main
     * without calling it would leave the console hanging; calling it twice is harmless. */
    start_exit_trace();
    wk_log("wiiukit: shutting down");
    wk_remote_stop();
    WHBLogPrint("wiiukit: remote stopped");
    wk_SDL_Quit();
    WHBLogPrint("wiiukit: bye");
    if (exit_trace) { fprintf(exit_trace, "wiiukit: bye\n"); fclose(exit_trace); exit_trace = NULL; }
    WHBLogUdpDeinit();
    WHBLogCafeDeinit();
#endif
}

static const char *join(const char *root, const char *rel) {
    static char bufs[4][WK_PATH_MAX];
    static int next;
    char *b = bufs[next];
    next = (next + 1) % 4;
    if (!inited) wk_init(NULL);
    while (rel && *rel == '/') rel++;
    snprintf(b, WK_PATH_MAX, "%s/%s", root, rel ? rel : "");
    return b;
}

const char *wk_data_path(const char *rel) {
    if (!inited) wk_init(NULL);
    return join(data_root, rel);
}

const char *wk_save_path(const char *rel) {
    if (!inited) wk_init(NULL);
    return join(save_root, rel);
}

char *wk_SDL_GetBasePath(void) {
    char buf[WK_PATH_MAX];
    snprintf(buf, sizeof buf, "%s", wk_data_path(""));
    return SDL_strdup(buf); /* wk_data_path("") already ends in '/' */
}

char *wk_SDL_GetPrefPath(const char *org, const char *app_name) {
    (void)org; (void)app_name;
    char buf[WK_PATH_MAX];
    snprintf(buf, sizeof buf, "%s", wk_save_path(""));
    return SDL_strdup(buf);
}

SDL_Surface *wk_SDL_ConvertSurfaceFormat_bytes(SDL_Surface *src, Uint32 format, Uint32 flags) {
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
    switch (format) {
    case SDL_PIXELFORMAT_ABGR8888: format = SDL_PIXELFORMAT_RGBA8888; break; /* bytes R G B A */
    case SDL_PIXELFORMAT_RGBA8888: format = SDL_PIXELFORMAT_ABGR8888; break; /* bytes A B G R */
    case SDL_PIXELFORMAT_ARGB8888: format = SDL_PIXELFORMAT_BGRA8888; break; /* bytes B G R A */
    case SDL_PIXELFORMAT_BGRA8888: format = SDL_PIXELFORMAT_ARGB8888; break; /* bytes A R G B */
    default: break;
    }
#endif
    return SDL_ConvertSurfaceFormat(src, format, flags);
}

/* ---- pad as keyboard ---------------------------------------------------- */

static const WkKeyMap default_map[] = {
    { SDL_CONTROLLER_BUTTON_DPAD_UP, SDLK_UP },
    { SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDLK_DOWN },
    { SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDLK_LEFT },
    { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDLK_RIGHT },
    { SDL_CONTROLLER_BUTTON_A, SDLK_RETURN },
    { SDL_CONTROLLER_BUTTON_B, SDLK_ESCAPE },
    { SDL_CONTROLLER_BUTTON_X, SDLK_SPACE },
    { SDL_CONTROLLER_BUTTON_Y, SDLK_z },
    { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDLK_a },
    { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDLK_s },
    { SDL_CONTROLLER_BUTTON_START, SDLK_p },
    { SDL_CONTROLLER_BUTTON_BACK, SDLK_TAB },
};

#define WK_MAX_MAP 32
#define WK_STICK_ON 16000
#define WK_STICK_OFF 10000

static WkKeyMap keymap[WK_MAX_MAP];
static int keymap_count;
static int stick_arrows;
static int watch_added;
static int stick_state[4]; /* left, right, up, down */

static void push_key(SDL_Keycode key, int down) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.timestamp = SDL_GetTicks();
    e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.key.keysym.sym = key;
    e.key.keysym.scancode = SDL_GetScancodeFromKey(key);
    SDL_Window *w = SDL_GetKeyboardFocus();
    if (!w) w = SDL_GetMouseFocus();
    e.key.windowID = w ? SDL_GetWindowID(w) : 0;
    /* Games that poll SDL_GetKeyboardState() instead of reading events: the
     * returned array is SDL's own live state, so update it as well. */
    if (e.key.keysym.scancode != SDL_SCANCODE_UNKNOWN)
        ((Uint8 *)SDL_GetKeyboardState(NULL))[e.key.keysym.scancode] = (Uint8)(down ? 1 : 0);
    SDL_PushEvent(&e);
}

static void stick_dir(int idx, int active, SDL_Keycode key) {
    if (active != stick_state[idx]) {
        stick_state[idx] = active;
        push_key(key, active);
    }
}

static int axis_state(int value, int was_on) {
    int mag = value < 0 ? -value : value;
    return mag > (was_on ? WK_STICK_OFF : WK_STICK_ON);
}

static int SDLCALL pad_watch(void *userdata, SDL_Event *ev) {
    (void)userdata;
    switch (ev->type) {
    case SDL_CONTROLLERDEVICEADDED:
        SDL_GameControllerOpen(ev->cdevice.which);
        break;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
        for (int i = 0; i < keymap_count; i++)
            if (keymap[i].button == ev->cbutton.button)
                push_key(keymap[i].key, ev->type == SDL_CONTROLLERBUTTONDOWN);
        break;
    case SDL_CONTROLLERAXISMOTION:
        if (!stick_arrows) break;
        if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
            int v = ev->caxis.value;
            stick_dir(0, v < 0 && axis_state(v, stick_state[0]), SDLK_LEFT);
            stick_dir(1, v > 0 && axis_state(v, stick_state[1]), SDLK_RIGHT);
        } else if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            int v = ev->caxis.value;
            stick_dir(2, v < 0 && axis_state(v, stick_state[2]), SDLK_UP);
            stick_dir(3, v > 0 && axis_state(v, stick_state[3]), SDLK_DOWN);
        }
        break;
    }
    return 0;
}

void wk_pad_as_keyboard(const WkKeyMap *map, int count, int stick_as_arrows) {
    if (!map) {
        map = default_map;
        count = (int)(sizeof default_map / sizeof default_map[0]);
    }
    if (count > WK_MAX_MAP) count = WK_MAX_MAP;
    memcpy(keymap, map, (size_t)count * sizeof *map);
    keymap_count = count;
    stick_arrows = stick_as_arrows;

    if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    if (!watch_added) {
        SDL_AddEventWatch(pad_watch, NULL);
        watch_added = 1;
    }
    /* Controllers present before the watch was installed. Opening one twice
     * only bumps its reference count. */
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) SDL_GameControllerOpen(i);
}

/* ---- window ------------------------------------------------------------- */

int wk_create_window_and_renderer(int width, int height, Uint32 window_flags,
                                  SDL_Window **window, SDL_Renderer **renderer) {
#ifdef __WIIU__
    /* The TV is 1280x720 whatever the game asks for: open that and let SDL
     * scale the game's own resolution into it, keeping the aspect ratio. */
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    if (SDL_CreateWindowAndRenderer(1280, 720, window_flags, window, renderer) != 0) return -1;
    SDL_RenderSetLogicalSize(*renderer, width, height);
    return 0;
#else
    return SDL_CreateWindowAndRenderer(width, height, window_flags, window, renderer);
#endif
}

SDL_Window *wk_create_window(const char *title, int x, int y, int w, int h, Uint32 flags) {
#ifdef __WIIU__
    (void)w; (void)h;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    return SDL_CreateWindow(title, x, y, 1280, 720, flags & ~(Uint32)(SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN));
#else
    return SDL_CreateWindow(title, x, y, w, h, flags);
#endif
}

void wk_set_window_size(SDL_Window *window, int w, int h) {
#ifdef __WIIU__
    (void)window; (void)w; (void)h;
#else
    SDL_SetWindowSize(window, w, h);
#endif
}

SDL_Texture *wk_create_texture(SDL_Renderer *renderer, Uint32 format, int access, int w, int h) {
#ifdef __WIIU__
    /* Render-target textures in a non-native format (e.g. ARGB8888) come out
     * with their colour channels rotated on the Wii U renderer. Nothing can
     * read a target texture's pixel layout directly, so use the renderer's
     * native format for those. */
    if (access == SDL_TEXTUREACCESS_TARGET) {
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(renderer, &info) == 0 && info.num_texture_formats > 0)
            format = info.texture_formats[0];
    }
#endif
    return SDL_CreateTexture(renderer, format, access, w, h);
}

/* ---- any-pad mode --------------------------------------------------------- */

#define WK_MAX_PADS 8
static SDL_GameController *all_pads[WK_MAX_PADS];
static int any_pads_on;

static void any_pad_open(int index) {
    if (!SDL_IsGameController(index)) return;
    SDL_GameController *c = SDL_GameControllerOpen(index);
    if (!c) return;
    for (int i = 0; i < WK_MAX_PADS; i++)
        if (all_pads[i] == c) { SDL_GameControllerClose(c); return; } /* already held: drop the extra reference */
    for (int i = 0; i < WK_MAX_PADS; i++)
        if (!all_pads[i]) {
            all_pads[i] = c;
            wk_log("wiiukit: controller %d: %s", index, SDL_GameControllerName(c) ? SDL_GameControllerName(c) : "?");
            return;
        }
    SDL_GameControllerClose(c);
}

static int SDLCALL any_pad_watch(void *userdata, SDL_Event *ev) {
    (void)userdata;
    if (ev->type == SDL_CONTROLLERDEVICEADDED) {
        any_pad_open(ev->cdevice.which);
    } else if (ev->type == SDL_CONTROLLERDEVICEREMOVED) {
        SDL_GameController *c = SDL_GameControllerFromInstanceID(ev->cdevice.which);
        for (int i = 0; i < WK_MAX_PADS; i++)
            if (c && all_pads[i] == c) { all_pads[i] = NULL; SDL_GameControllerClose(c); }
    }
    return 0;
}

void wk_pads_any(void) {
    if (any_pads_on) return;
    any_pads_on = 1;
    if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    SDL_AddEventWatch(any_pad_watch, NULL);
    for (int i = 0; i < SDL_NumJoysticks(); i++) any_pad_open(i);
}

Sint16 wk_SDL_GameControllerGetAxis(SDL_GameController *pad, SDL_GameControllerAxis axis) {
    Sint16 remote = wk_remote_axis(axis);
    if (remote) return remote;
    if (!any_pads_on) return SDL_GameControllerGetAxis(pad, axis);
    int best = 0;
    for (int i = 0; i < WK_MAX_PADS; i++) {
        if (!all_pads[i]) continue;
        int v = SDL_GameControllerGetAxis(all_pads[i], axis);
        if ((v < 0 ? -v : v) > (best < 0 ? -best : best)) best = v;
    }
    return (Sint16)best;
}

Uint8 wk_SDL_GameControllerGetButton(SDL_GameController *pad, SDL_GameControllerButton button) {
    if (wk_remote_button(button)) return 1;
    if (!any_pads_on) return SDL_GameControllerGetButton(pad, button);
    for (int i = 0; i < WK_MAX_PADS; i++)
        if (all_pads[i] && SDL_GameControllerGetButton(all_pads[i], button)) return 1;
    return 0;
}
