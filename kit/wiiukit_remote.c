/* wiiukit remote: lets a PC drive a kit game over the network, for testing on
 * a real console. Off unless switched on:
 *   Wii U:   a file sd:/wiiu/wiiukit-remote exists (enables every kit game)
 *            or the game's content holds a file named wk-remote
 *   desktop: environment variable WK_REMOTE=1
 * It then listens on TCP port 4406 for line commands (see kit/remote.py, the
 * PC side) and announces itself on UDP port 4407 every two seconds.
 *
 *   ping                      -> ok wiiukit <app>
 *   shot [MAXW]               -> png <bytes>\n<PNG data>   (next frame, scaled to MAXW wide)
 *   button NAME down|up       -> ok      NAME: a b x y plus minus l r up down left right
 *                                          ls rs home, or SDL names (dpup, leftshoulder...)
 *   press NAME [MS]           -> ok      down, wait MS (default 120), up
 *   axis NAME VALUE           -> ok      NAME: lx ly rx ry zl zr (or SDL names), VALUE -1..1
 *   key NAME down|up|press    -> ok      SDL key names: Return, Escape, Left, A...
 *   touch X Y [MS]            -> ok      a tap at window pixel X,Y
 *   log                       -> log <n>\n<n lines>        (lines since the last `log`)
 *   quit                      -> ok      sends SDL_QUIT
 */
#include "wiiukit.h"

#undef SDL_RenderPresent

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <zlib.h>

#ifdef __WIIU__
#include <coreinit/thread.h>
#include <nn/ac.h>
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>

#define WK_REMOTE_PORT 4406
#define WK_ANNOUNCE_PORT 4407
#define LOG_LINES 400
#define LOG_LEN 240

static SDL_Thread *thread;
static volatile int stop_flag;
static int enabled;
static char app_name[64];

/* ---- log ring ------------------------------------------------------------- */

static SDL_mutex *log_lock;
static char log_ring[LOG_LINES][LOG_LEN];
static int log_head, log_count;

void wk_remote_log(const char *line) {
    if (!enabled || !log_lock) return;
    SDL_LockMutex(log_lock);
    snprintf(log_ring[log_head], LOG_LEN, "%s", line);
    log_head = (log_head + 1) % LOG_LINES;
    if (log_count < LOG_LINES) log_count++;
    SDL_UnlockMutex(log_lock);
}

/* ---- virtual pad ---------------------------------------------------------- */

static volatile Uint32 vbuttons;            /* bit per SDL_GameControllerButton */
static volatile Sint16 vaxes[SDL_CONTROLLER_AXIS_MAX];

int wk_remote_button(SDL_GameControllerButton b) {
    return enabled && b >= 0 && b < 32 && (vbuttons >> b) & 1;
}

Sint16 wk_remote_axis(SDL_GameControllerAxis a) {
    return enabled && a >= 0 && a < SDL_CONTROLLER_AXIS_MAX ? vaxes[a] : 0;
}

/* ---- switches set from the PC -------------------------------------------- */

#define KNOBS 32
static char knob_name[KNOBS][24];
static volatile int knob_val[KNOBS];
static volatile int knob_count;

int wk_remote_knob(const char *name) {
    if (!enabled) return 0;
    for (int i = 0; i < knob_count; i++)
        if (!strcmp(knob_name[i], name)) return knob_val[i];
    return 0;
}

static int set_knob(const char *name, int value) {
    for (int i = 0; i < knob_count; i++)
        if (!strcmp(knob_name[i], name)) { knob_val[i] = value; return 1; }
    if (knob_count >= KNOBS || strlen(name) >= sizeof knob_name[0]) return 0;
    strcpy(knob_name[knob_count], name);
    knob_val[knob_count] = value;
    knob_count++; /* published last: readers on other threads never see a half-written name */
    return 1;
}

static SDL_JoystickID first_pad_id(void) {
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) return SDL_JoystickGetDeviceInstanceID(i);
    return 0;
}

static int button_from_name(const char *n) {
    static const struct { const char *alias; SDL_GameControllerButton b; } aliases[] = {
        {"plus", SDL_CONTROLLER_BUTTON_START}, {"minus", SDL_CONTROLLER_BUTTON_BACK},
        {"l", SDL_CONTROLLER_BUTTON_LEFTSHOULDER}, {"r", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER},
        {"up", SDL_CONTROLLER_BUTTON_DPAD_UP}, {"down", SDL_CONTROLLER_BUTTON_DPAD_DOWN},
        {"left", SDL_CONTROLLER_BUTTON_DPAD_LEFT}, {"right", SDL_CONTROLLER_BUTTON_DPAD_RIGHT},
        {"ls", SDL_CONTROLLER_BUTTON_LEFTSTICK}, {"rs", SDL_CONTROLLER_BUTTON_RIGHTSTICK},
        {"home", SDL_CONTROLLER_BUTTON_GUIDE},
    };
    for (size_t i = 0; i < sizeof aliases / sizeof aliases[0]; i++)
        if (!SDL_strcasecmp(n, aliases[i].alias)) return aliases[i].b;
    return SDL_GameControllerGetButtonFromString(n);
}

static int axis_from_name(const char *n) {
    static const struct { const char *alias; SDL_GameControllerAxis a; } aliases[] = {
        {"lx", SDL_CONTROLLER_AXIS_LEFTX}, {"ly", SDL_CONTROLLER_AXIS_LEFTY},
        {"rx", SDL_CONTROLLER_AXIS_RIGHTX}, {"ry", SDL_CONTROLLER_AXIS_RIGHTY},
        {"zl", SDL_CONTROLLER_AXIS_TRIGGERLEFT}, {"zr", SDL_CONTROLLER_AXIS_TRIGGERRIGHT},
    };
    for (size_t i = 0; i < sizeof aliases / sizeof aliases[0]; i++)
        if (!SDL_strcasecmp(n, aliases[i].alias)) return aliases[i].a;
    return SDL_GameControllerGetAxisFromString(n);
}

static void set_button(int b, int down) {
    if (b < 0 || b >= 32) return;
    if (down) vbuttons |= 1u << b; else vbuttons &= ~(1u << b);
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
    e.cbutton.which = first_pad_id();
    e.cbutton.button = (Uint8)b;
    e.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.cbutton.timestamp = SDL_GetTicks();
    SDL_PushEvent(&e);
}

static void set_axis(int a, float v) {
    if (a < 0 || a >= SDL_CONTROLLER_AXIS_MAX) return;
    if (v > 1) v = 1;
    if (v < -1) v = -1;
    Sint16 iv = (Sint16)(v * 32767.0f);
    vaxes[a] = iv;
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_CONTROLLERAXISMOTION;
    e.caxis.which = first_pad_id();
    e.caxis.axis = (Uint8)a;
    e.caxis.value = iv;
    e.caxis.timestamp = SDL_GetTicks();
    SDL_PushEvent(&e);
}

static void push_key(const char *name, int down) {
    SDL_Keycode k = SDL_GetKeyFromName(name);
    if (k == SDLK_UNKNOWN) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.key.keysym.sym = k;
    e.key.keysym.scancode = SDL_GetScancodeFromKey(k);
    SDL_Window *w = SDL_GetKeyboardFocus();
    e.key.windowID = w ? SDL_GetWindowID(w) : 0;
    e.key.timestamp = SDL_GetTicks();
    if (e.key.keysym.scancode != SDL_SCANCODE_UNKNOWN)
        ((Uint8 *)SDL_GetKeyboardState(NULL))[e.key.keysym.scancode] = (Uint8)(down ? 1 : 0);
    SDL_PushEvent(&e);
}

static void push_tap(int x, int y, int ms) {
    SDL_Window *w = SDL_GetMouseFocus();
    if (!w) w = SDL_GetKeyboardFocus();
    Uint32 wid = w ? SDL_GetWindowID(w) : 0;
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_MOUSEMOTION;
    e.motion.windowID = wid; e.motion.x = x; e.motion.y = y;
    SDL_PushEvent(&e);
    SDL_zero(e);
    e.type = SDL_MOUSEBUTTONDOWN;
    e.button.windowID = wid; e.button.button = SDL_BUTTON_LEFT; e.button.state = SDL_PRESSED;
    e.button.clicks = 1; e.button.x = x; e.button.y = y;
    SDL_PushEvent(&e);
    SDL_Delay((Uint32)ms);
    e.type = SDL_MOUSEBUTTONUP;
    e.button.state = SDL_RELEASED;
    SDL_PushEvent(&e);
}

/* ---- screenshots ---------------------------------------------------------- */

static volatile int shot_wanted;   /* max width asked for, 0 = none */
static SDL_sem *shot_done;
static unsigned char *shot_rgb;    /* RGB, shot_w x shot_h */
static int shot_w, shot_h;

int wk_remote_capture_wanted(void) { return enabled ? shot_wanted : 0; }

void wk_remote_capture_submit(const unsigned char *rgba, int w, int h, int pitch) {
    int maxw = shot_wanted;
    if (!maxw) return;
    int ow = w, oh = h;
    if (ow > maxw) { oh = (int)((long)h * maxw / w); ow = maxw; }
    unsigned char *out = (unsigned char *)malloc((size_t)ow * oh * 3);
    if (out) {
        for (int y = 0; y < oh; y++) {
            const unsigned char *row = rgba + (size_t)((long)y * h / oh) * pitch;
            for (int x = 0; x < ow; x++) {
                const unsigned char *p = row + (size_t)((long)x * w / ow) * 4;
                unsigned char *q = out + ((size_t)y * ow + x) * 3;
                q[0] = p[0]; q[1] = p[1]; q[2] = p[2];
            }
        }
    }
    free(shot_rgb);
    shot_rgb = out;
    shot_w = ow; shot_h = oh;
    shot_wanted = 0;
    SDL_SemPost(shot_done);
}

/* SDL_Renderer games: present goes through here (kit/wiiukit_hooks.h). */
void wk_SDL_RenderPresent(SDL_Renderer *r) {
    int maxw = wk_remote_capture_wanted();
    if (maxw && r) {
        SDL_Rect vp;
        int w, h;
        SDL_GetRendererOutputSize(r, &w, &h);
        SDL_RenderGetViewport(r, &vp);
        /* read the whole output, not just the logical viewport */
        SDL_RenderSetViewport(r, NULL);
        SDL_Rect all = {0, 0, w, h};
        unsigned char *buf = (unsigned char *)malloc((size_t)w * h * 4);
        if (buf && SDL_RenderReadPixels(r, &all, SDL_PIXELFORMAT_RGBA32, buf, w * 4) == 0)
            wk_remote_capture_submit(buf, w, h, w * 4);
        free(buf);
        SDL_RenderSetViewport(r, &vp);
    }
    SDL_RenderPresent(r);
}

static void put32(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v;
}

/* A PNG of shot_rgb; caller frees. */
static unsigned char *encode_png(size_t *len) {
    size_t raw_len = (size_t)(shot_w * 3 + 1) * shot_h;
    unsigned char *raw = (unsigned char *)malloc(raw_len);
    if (!raw) return NULL;
    for (int y = 0; y < shot_h; y++) {
        raw[(size_t)y * (shot_w * 3 + 1)] = 0; /* filter: none */
        memcpy(raw + (size_t)y * (shot_w * 3 + 1) + 1, shot_rgb + (size_t)y * shot_w * 3, (size_t)shot_w * 3);
    }
    uLongf zlen = compressBound((uLong)raw_len);
    unsigned char *png = (unsigned char *)malloc(8 + 25 + 12 + zlen + 12);
    if (!png) { free(raw); return NULL; }
    if (compress2(png + 8 + 25 + 8, &zlen, raw, (uLong)raw_len, 1) != Z_OK) { free(raw); free(png); return NULL; }
    free(raw);
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    unsigned char *p = png;
    memcpy(p, sig, 8); p += 8;
    put32(p, 13); memcpy(p + 4, "IHDR", 4);
    put32(p + 8, (unsigned long)shot_w); put32(p + 12, (unsigned long)shot_h);
    p[16] = 8; p[17] = 2; p[18] = 0; p[19] = 0; p[20] = 0; /* 8-bit RGB */
    put32(p + 21, crc32(0, p + 4, 17)); p += 25;
    put32(p, zlen); memcpy(p + 4, "IDAT", 4);
    put32(p + 8 + zlen, crc32(0, p + 4, (uInt)(4 + zlen))); p += 12 + zlen;
    put32(p, 0); memcpy(p + 4, "IEND", 4); put32(p + 8, crc32(0, p + 4, 4)); p += 12;
    *len = (size_t)(p - png);
    return png;
}

/* ---- server --------------------------------------------------------------- */

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    while (len) {
        int n = (int)send(fd, p, len > 65536 ? 65536 : len, 0);
        if (n <= 0) return -1;
        p += n; len -= (size_t)n;
    }
    return 0;
}

static int sendf(int fd, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return send_all(fd, buf, (size_t)(n < (int)sizeof buf ? n : (int)sizeof buf - 1));
}

/* put PATH SIZE, then SIZE bytes: writes a file under sd:/wiiu/ (PATH relative to it),
 * so `wiiu remote push` can update a game's content without taking the card out.
 * `have` bytes of the data already arrived after the line; returns how many it used. */
static int make_dirs(char *path) {
    for (char *p = strchr(path + 1, '/'); p; p = strchr(p + 1, '/')) {
        *p = 0;
        mkdir(path, 0777);
        *p = '/';
    }
    return 0;
}
/* A remote PATH: relative to sd:/wiiu/, or to the card's root with the prefix
 * "sd:/" (sd:/install/... for WUP Installer, sd:/otp.bin). Absolute paths, ".."
 * and the roots themselves are refused, so nothing outside the SD card is
 * reachable and the whole card cannot be deleted. */
static int sd_path(const char *rel, char *out, size_t n) {
#ifdef __WIIU__
    const char *card = "fs:/vol/external01/";
#else
    const char *card = "wiiukit-put/sd/"; /* desktop: next to the game, for testing */
#endif
    const char *root = "wiiu/";
    if (!strncmp(rel, "sd:/", 4)) { rel += 4; root = ""; }
    if (!rel[0] || rel[0] == '/' || strstr(rel, "..") != NULL) return 0;
    snprintf(out, n, "%s%s%s", card, root, rel);
    return 1;
}

static void handle_get(int fd, const char *rel) {
    char path[400];
    if (!sd_path(rel, path, sizeof path)) { sendf(fd, "err path must be under sd:/wiiu/ or start with sd:/\n"); return; }
    FILE *f = fopen(path, "rb");
    if (!f) { sendf(fd, "err cannot read %s\n", path); return; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    sendf(fd, "ok %ld\n", size);
    unsigned char chunk[4096];
    size_t r;
    while ((r = fread(chunk, 1, sizeof chunk, f)) > 0) send_all(fd, chunk, r);
    fclose(f);
    wk_log("get: %s (%ld KiB)", rel, (size + 1023) / 1024);
}

/* a file, or a folder and everything in it; returns the number of entries removed */
static int remove_tree(const char *path) {
    DIR *d = opendir(path);
    if (!d) return remove(path) == 0;
    int n = 0;
    struct dirent *e;
    char sub[512];
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        n += remove_tree(sub);
    }
    closedir(d);
    return n + (rmdir(path) == 0);
}

static void handle_rm(int fd, const char *rel) {
    char path[400];
    if (!sd_path(rel, path, sizeof path)) { sendf(fd, "err path must be under sd:/wiiu/ or start with sd:/\n"); return; }
    size_t len = strlen(path);
    while (len && path[len - 1] == '/') path[--len] = 0;
    int n = remove_tree(path);
    if (!n) { sendf(fd, "err nothing removed at %s\n", path); return; }
    sendf(fd, "ok %d\n", n);
    wk_log("rm: %s (%d entr%s)", rel, n, n == 1 ? "y" : "ies");
}

static size_t handle_put(int fd, const char *line, const unsigned char *have, size_t have_len) {
    char rel[256] = "";
    unsigned long size = 0;
    if (sscanf(line, "put %255s %lu", rel, &size) != 2) { sendf(fd, "err usage: put PATH SIZE\n"); return 0; }
    size_t took = have_len < size ? have_len : size;
    char path[400], tmp[410];
    int bad = !sd_path(rel, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.part", path);
    FILE *f = NULL;
    if (!bad) { make_dirs(tmp); f = fopen(tmp, "wb"); }
    if (f && size >= 256 * 1024) wk_log("put: receiving %s (%lu KiB)...", rel, (size + 1023) / 1024);
    if (f) fwrite(have, 1, took, f);
    unsigned long left = size - took;
    unsigned char chunk[4096];
    while (left > 0) { /* the client socket is blocking */
        int r = (int)recv(fd, chunk, left < sizeof chunk ? left : sizeof chunk, 0);
        if (r <= 0) break;
        if (f) fwrite(chunk, 1, (size_t)r, f);
        left -= (unsigned long)r;
    }
    if (f) {
        fclose(f);
        if (left == 0) { remove(path); rename(tmp, path); } else remove(tmp);
    }
    if (bad) { sendf(fd, "err path must be under sd:/wiiu/ or start with sd:/\n"); wk_log("put: refused %s", rel); }
    else if (!f) { sendf(fd, "err cannot write %s\n", path); wk_log("put: cannot write %s", rel); }
    else if (left) { sendf(fd, "err connection lost\n"); wk_log("put: connection lost during %s", rel); }
    else { sendf(fd, "ok %lu\n", size); wk_log("put: %s (%lu KiB)", rel, (size + 1023) / 1024); }
    return took;
}

static void handle(int fd, char *line) {
    char cmd[32] = "", a[64] = "", b[64] = "", c[64] = "";
    sscanf(line, "%31s %63s %63s %63s", cmd, a, b, c);
    if (!strcmp(cmd, "ping")) {
        sendf(fd, "ok wiiukit %s\n", app_name);
    } else if (!strcmp(cmd, "shot")) {
        int maxw = a[0] ? atoi(a) : 960;
        if (maxw < 64) maxw = 64;
        while (SDL_SemTryWait(shot_done) == 0) {}
        shot_wanted = maxw;
        if (SDL_SemWaitTimeout(shot_done, 5000) != 0) { shot_wanted = 0; sendf(fd, "err no frame drawn within 5 s\n"); return; }
        size_t len = 0;
        unsigned char *png = shot_rgb ? encode_png(&len) : NULL;
        if (!png) { sendf(fd, "err encoding failed\n"); return; }
        sendf(fd, "png %lu\n", (unsigned long)len);
        send_all(fd, png, len);
        free(png);
    } else if (!strcmp(cmd, "get")) {
        handle_get(fd, a);
    } else if (!strcmp(cmd, "rm")) {
        handle_rm(fd, a);
    } else if (!strcmp(cmd, "note")) {   /* a line for the console's log (and the SD Installer's screen) */
        const char *t = line + 4;
        while (*t == ' ') t++;
        wk_log("note: %s", t);
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "button")) {
        int bt = button_from_name(a);
        if (bt < 0) { sendf(fd, "err unknown button %s\n", a); return; }
        set_button(bt, !strcmp(b, "down"));
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "press")) {
        int bt = button_from_name(a);
        if (bt < 0) { sendf(fd, "err unknown button %s\n", a); return; }
        set_button(bt, 1);
        SDL_Delay((Uint32)(b[0] ? atoi(b) : 120));
        set_button(bt, 0);
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "axis")) {
        int ax = axis_from_name(a);
        if (ax < 0) { sendf(fd, "err unknown axis %s\n", a); return; }
        set_axis(ax, (float)atof(b));
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "key")) {
        if (SDL_GetKeyFromName(a) == SDLK_UNKNOWN) { sendf(fd, "err unknown key %s\n", a); return; }
        if (!strcmp(b, "press")) { push_key(a, 1); SDL_Delay((Uint32)(c[0] ? atoi(c) : 120)); push_key(a, 0); }
        else push_key(a, !strcmp(b, "down"));
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "touch")) {
        push_tap(atoi(a), atoi(b), c[0] ? atoi(c) : 80);
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "finger")) {   /* a touch on the GamePad screen, 854x480 pixels */
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_FINGERDOWN;
        e.tfinger.touchId = 1; e.tfinger.fingerId = 1; e.tfinger.pressure = 1.0f;
        e.tfinger.x = (float)atoi(a) / 854.0f; e.tfinger.y = (float)atoi(b) / 480.0f;
        SDL_PushEvent(&e);
        SDL_Delay((Uint32)(c[0] ? atoi(c) : 80));
        e.type = SDL_FINGERUP;
        SDL_PushEvent(&e);
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "drag")) {     /* drag X0 Y0 X1 Y1 [MS]: a finger moving across the GamePad screen */
        int v[5] = {0, 0, 0, 0, 400};
        sscanf(line, "%*s %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4]);
        SDL_Event e;
        SDL_zero(e);
        e.tfinger.touchId = 1; e.tfinger.fingerId = 1; e.tfinger.pressure = 1.0f;
        int steps = v[4] / 20 > 1 ? v[4] / 20 : 1;
        for (int i = 0; i <= steps; i++) {
            e.type = i == 0 ? SDL_FINGERDOWN : SDL_FINGERMOTION;
            e.tfinger.x = ((float)v[0] + (float)(v[2] - v[0]) * (float)i / (float)steps) / 854.0f;
            e.tfinger.y = ((float)v[1] + (float)(v[3] - v[1]) * (float)i / (float)steps) / 480.0f;
            SDL_PushEvent(&e);
            SDL_Delay(20);
        }
        e.type = SDL_FINGERUP;
        SDL_PushEvent(&e);
        sendf(fd, "ok\n");
    } else if (!strcmp(cmd, "log")) {
        SDL_LockMutex(log_lock);
        int n = log_count, start = (log_head - log_count + LOG_LINES) % LOG_LINES;
        char *text = (char *)malloc((size_t)n * (LOG_LEN + 1) + 1);
        size_t off = 0;
        for (int i = 0; text && i < n; i++) {
            size_t l = strlen(log_ring[(start + i) % LOG_LINES]);
            memcpy(text + off, log_ring[(start + i) % LOG_LINES], l);
            off += l;
            if (!l || text[off - 1] != '\n') text[off++] = '\n';
        }
        log_count = 0;
        SDL_UnlockMutex(log_lock);
        sendf(fd, "log %lu\n", (unsigned long)off);
        if (text) send_all(fd, text, off);
        free(text);
    } else if (!strcmp(cmd, "set")) {
        if (a[0]) {
            if (!set_knob(a, atoi(b))) { sendf(fd, "err too many switches\n"); return; }
            sendf(fd, "ok %s=%d\n", a, atoi(b));
        } else {
            char list[KNOBS * 32] = "";
            for (int i = 0; i < knob_count; i++)
                snprintf(list + strlen(list), sizeof list - strlen(list), " %s=%d", knob_name[i], knob_val[i]);
            sendf(fd, "ok%s\n", list);
        }
    } else if (!strcmp(cmd, "quit")) {
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_QUIT;
        SDL_PushEvent(&e);
        sendf(fd, "ok\n");
    } else {
        sendf(fd, "err unknown command %s\n", cmd);
    }
}

static void set_nonblocking(int fd, int on) {
#ifdef __WIIU__
    setsockopt(fd, SOL_SOCKET, SO_NONBLOCK, (const char *)&on, sizeof on);
#else
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
#endif
}

static int SDLCALL server(void *unused) {
    (void)unused;
#ifdef __WIIU__
    /* keep the network off the game's core (the main thread runs on core 1) */
    OSSetThreadAffinity(OSGetCurrentThread(), OS_THREAD_ATTRIB_AFFINITY_CPU2);
#endif
    int ls = (int)socket(AF_INET, SOCK_STREAM, 0);
    int us = (int)socket(AF_INET, SOCK_DGRAM, 0);
    if (ls < 0) { wk_log("remote: no socket"); return 0; }
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
    if (us >= 0) setsockopt(us, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(WK_REMOTE_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    /* accept() only runs when select() says a client waits; non-blocking because Cemu has no
       blocking accept */
    set_nonblocking(ls, 1);
    if (bind(ls, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(ls, 2) != 0) {
        wk_log("remote: cannot listen on port %d", WK_REMOTE_PORT);
        close(ls);
        return 0;
    }
    struct sockaddr_in bc;
    memset(&bc, 0, sizeof bc);
    bc.sin_family = AF_INET;
    bc.sin_port = htons(WK_ANNOUNCE_PORT);
    bc.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    char announce[128];
    snprintf(announce, sizeof announce, "wiiukit-remote %s %d", app_name, WK_REMOTE_PORT);

    int client = -1;
    char buf[1024];
    size_t used = 0;
    Uint32 last_announce = 0;
    while (!stop_flag) {
        if (us >= 0 && SDL_GetTicks() - last_announce > 2000) {
            sendto(us, announce, strlen(announce), 0, (struct sockaddr *)&bc, sizeof bc);
            last_announce = SDL_GetTicks();
        }
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(ls, &rd);
        int maxfd = ls;
        if (client >= 0) { FD_SET(client, &rd); if (client > maxfd) maxfd = client; }
        /* poll, then sleep: in Cemu a waiting select() blocks the whole emulated core, game included */
        struct timeval tv = {0, 0};
        int n = select(maxfd + 1, &rd, NULL, NULL, &tv);
        if (n <= 0) {
            /* Never spin: Cemu's select() returns at once, and a busy thread here starves the
               game (it dropped to 1 fps). 20 ms is plenty for a test remote. */
            SDL_Delay(20);
            continue;
        }
        if (FD_ISSET(ls, &rd)) {
            /* a real address buffer: Cemu's accept() crashes on NULL */
            struct sockaddr_in peer;
            socklen_t peer_len = sizeof peer;
            int c = (int)accept(ls, (struct sockaddr *)&peer, &peer_len);
            if (c >= 0) {
                set_nonblocking(c, 0); /* replies are written with blocking sends */
                if (client >= 0) close(client); /* one client at a time: the newest wins */
                client = c;
                used = 0;
            }
        }
        if (client >= 0 && FD_ISSET(client, &rd)) {
            int r = (int)recv(client, buf + used, sizeof buf - 1 - used, 0);
            if (r <= 0) { close(client); client = -1; continue; }
            used += (size_t)r;
            buf[used] = 0;
            char *nl;
            while ((nl = strchr(buf, '\n'))) {
                *nl = 0;
                if (nl > buf && nl[-1] == '\r') nl[-1] = 0;
                size_t rest = used - (size_t)(nl + 1 - buf);
                if (!strncmp(buf, "put ", 4)) {
                    /* its data follows the line: part of it may already be in buf */
                    size_t took = handle_put(client, buf, (unsigned char *)nl + 1, rest);
                    nl += took;
                    rest -= took;
                } else if (buf[0]) {
                    handle(client, buf);
                }
                memmove(buf, nl + 1, rest);
                used = rest;
                buf[used] = 0;
            }
            if (used >= sizeof buf - 1) used = 0; /* an overlong line: drop it */
        }
    }
    if (client >= 0) close(client);
    close(ls);
    if (us >= 0) close(us);
    return 0;
}

static int switched_on(void) {
#ifdef __WIIU__
    FILE *f = fopen("fs:/vol/external01/wiiu/wiiukit-remote", "rb");
    if (!f) f = fopen(wk_data_path("wk-remote"), "rb");
    if (f) { fclose(f); return 1; }
    return 0;
#else
    const char *e = getenv("WK_REMOTE");
    return e && *e && strcmp(e, "0");
#endif
}

void wk_remote_start(const char *app) {
    if (thread || !switched_on()) return;
    snprintf(app_name, sizeof app_name, "%s", app ? app : "?");
    log_lock = SDL_CreateMutex();
    shot_done = SDL_CreateSemaphore(0);
    enabled = 1;
    stop_flag = 0;
    thread = SDL_CreateThread(server, "wk-remote", NULL);
#ifdef __WIIU__
    uint32_t ip = 0;
    ACInitialize();
    if (NNResult_IsSuccess(ACGetAssignedAddress(&ip)) && ip)
        wk_log("remote: on, at %u.%u.%u.%u port %d", (unsigned)(ip >> 24), (unsigned)(ip >> 16) & 255, (unsigned)(ip >> 8) & 255,
               (unsigned)ip & 255, WK_REMOTE_PORT);
    else
        wk_log("remote: on, port %d (address unknown)", WK_REMOTE_PORT);
#else
    wk_log("remote: on, port %d", WK_REMOTE_PORT);
#endif
}

void wk_remote_stop(void) {
    if (!thread) return;
    wk_log("wiiukit: stopping the remote");
    stop_flag = 1;
    SDL_WaitThread(thread, NULL);
    thread = NULL;
    enabled = 0;
}
