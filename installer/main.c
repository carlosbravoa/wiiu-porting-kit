/* SD Installer: a kit app that does nothing but keep the remote on, so a PC
 * can copy games to the SD card over the network while it runs:
 *
 *     ./wiiu install ports/NAME          (from the kit, after ./wiiu build)
 *
 * It shows the console's address and the files as they arrive.
 * B, + or HOME leave. */
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <stdio.h>
#include <string.h>

#ifdef __WIIU__
#include <nn/ac.h>
#endif

#include "wiiukit.h"

#define W 1280
#define H 720
#define LINES 15

static SDL_mutex *lock;
static char lines[LINES][160];
static int line_count, files_in;
static char receiving[160];   /* the big file coming in now, if any */
static char done[160];        /* "done: APP installed (...)" from ./wiiu install, until the next file */

/* DejaVu Sans, built into the program (font_data.c, made from font/DejaVuSans.ttf
 * at build time): sent the first time with wiiload, the app has no files on the card */
extern const unsigned char font_data[];
extern const unsigned int font_size;

static void on_log(const char *line) {
    if (strncmp(line, "put: ", 5) != 0 && strncmp(line, "get: ", 5) != 0 && strncmp(line, "rm: ", 4) != 0 &&
        strncmp(line, "remote: ", 8) != 0 && strncmp(line, "note: ", 6) != 0) return;
    SDL_LockMutex(lock);
    if (strncmp(line, "note: done: ", 12) == 0) {
        snprintf(done, sizeof done, "Done: %s", line + 12);
        SDL_UnlockMutex(lock);
        return;
    }
    if (strncmp(line, "put: ", 5) == 0) done[0] = 0;
    if (strstr(line, "...")) {   /* "put: receiving X (N KiB)...": shown until it is done */
        snprintf(receiving, sizeof receiving, "%s", line + 5);
        SDL_UnlockMutex(lock);
        return;
    }
    if (strncmp(line, "put: ", 5) == 0) receiving[0] = 0;
    if (line_count == LINES) {
        memmove(lines[0], lines[1], sizeof lines[0] * (LINES - 1));
        line_count--;
    }
    snprintf(lines[line_count++], sizeof lines[0], "%s", line);
    if (strncmp(line, "put: ", 5) == 0 && strstr(line, "KiB)")) files_in++;
    SDL_UnlockMutex(lock);
}

/* A frame's text textures live until the frame after it is shown: the Wii U
 * draws later than SDL_RenderCopy returns, and a texture freed at once had its
 * memory reused by the next line's (rows showed the wrong file names). */
static SDL_Texture *frame_tex[2][64];
static int frame_n[2], cur;

static void free_frame_textures(void) {   /* after a present: free the frame before it */
    cur ^= 1;
    for (int i = 0; i < frame_n[cur]; i++) SDL_DestroyTexture(frame_tex[cur][i]);
    frame_n[cur] = 0;
}

static void text(SDL_Renderer *ren, TTF_Font *font, const char *s, int x, int y, SDL_Color c) {
    if (!font || !s[0]) return;
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, s, c);
    if (!surf) return;
    SDL_Texture *t = SDL_CreateTextureFromSurface(ren, surf);
    SDL_Rect r = { x, y, surf->w, surf->h };
    SDL_FreeSurface(surf);
    if (!t) return;
    SDL_RenderCopy(ren, t, NULL, &r);
    if (frame_n[cur] < 64) frame_tex[cur][frame_n[cur]++] = t;
    else SDL_DestroyTexture(t);
}

static void address(char *out, size_t n) {
    snprintf(out, n, "address unknown");
#ifdef __WIIU__
    uint32_t ip = 0;
    ACInitialize();
    if (NNResult_IsSuccess(ACGetAssignedAddress(&ip)) && ip)
        snprintf(out, n, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)(ip >> 16) & 255, (unsigned)(ip >> 8) & 255, (unsigned)ip & 255);
#endif
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    lock = SDL_CreateMutex();
    wk_set_log_listener(on_log);
    wk_init("installer");   /* content/wk-remote keeps the remote on for this app */

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0 || TTF_Init() != 0) {
        wk_log("init: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("SD Installer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, 0);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC) : NULL;
    TTF_Font *big = TTF_OpenFontRW(SDL_RWFromConstMem(font_data, (int)font_size), 1, 44);
    TTF_Font *small = TTF_OpenFontRW(SDL_RWFromConstMem(font_data, (int)font_size), 1, 24);
    TTF_Font *mid = TTF_OpenFontRW(SDL_RWFromConstMem(font_data, (int)font_size), 1, 32);
    if (!ren) {
        wk_log("window: %s", SDL_GetError());
        return 1;
    }
    if (!big || !small) wk_log("installer: font: %s", TTF_GetError());
    SDL_RenderSetLogicalSize(ren, W, H);
    wk_pad_as_keyboard(NULL, 0, 0);   /* B = Escape, + = Return... */

    char ip[32], hint[160];
    address(ip, sizeof ip);
    snprintf(hint, sizeof hint, "On the PC, in the kit:   ./wiiu install ports/NAME %s", ip);
    const SDL_Color white = { 255, 255, 255, 255 }, grey = { 170, 180, 200, 255 }, green = { 140, 230, 150, 255 };

    int running = 1;
    while (running && !wk_exiting()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            if (e.type == SDL_KEYDOWN && (e.key.keysym.sym == SDLK_ESCAPE || e.key.keysym.sym == SDLK_RETURN)) running = 0;
        }
        SDL_SetRenderDrawColor(ren, 22, 26, 40, 255);
        SDL_RenderClear(ren);
        text(ren, big, "SD Installer", 80, 60, white);
        char status[64];
        SDL_LockMutex(lock);
        snprintf(status, sizeof status, "Ready at %s  -  %d file(s) received", ip, files_in);
        text(ren, small, status, 80, 135, green);
        text(ren, small, hint, 80, 175, grey);
        /* the list scrolls inside 240..LIST_END: the newest lines, and the file coming in */
        const int LIST_END = H - 190, ROW = 28;
        int room = (LIST_END - 240) / ROW - (receiving[0] ? 1 : 0);
        int first = line_count > room ? line_count - room : 0;
        int y = 240;
        for (int i = first; i < line_count; i++, y += ROW) text(ren, small, lines[i], 80, y, white);
        if (receiving[0]) {
            char r[200];
            snprintf(r, sizeof r, "Now: %s", receiving);
            text(ren, small, r, 80, y, green);
        }
        if (!line_count && !receiving[0]) text(ren, small, "Waiting for files...", 80, 240, grey);
        if (done[0]) {   /* a banner of its own below the list */
            SDL_Rect band = { 60, H - 170, W - 120, 96 };
            SDL_SetRenderDrawColor(ren, 30, 90, 50, 255);
            SDL_RenderFillRect(ren, &band);
            text(ren, mid, done, 80, H - 160, white);
            text(ren, small, "You can exit now (B), or install something else.", 80, H - 115, (SDL_Color){ 200, 240, 205, 255 });
        }
        SDL_UnlockMutex(lock);
        text(ren, small, "B or HOME: exit", 80, H - 52, grey);
        SDL_RenderPresent(ren);
        free_frame_textures();
    }

    if (big) TTF_CloseFont(big);
    if (small) TTF_CloseFont(small);
    if (mid) TTF_CloseFont(mid);
    TTF_Quit();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    wk_shutdown();
    return 0;
}
