/* Kit self-test: one screen that exercises video, pad, touch, audio,
 * asset loading and saving. Left square green = asset read OK,
 * right square green = save file written and read back OK.
 * D-pad / stick / arrows move the box, A (Return) beeps, touch moves the
 * box to the finger, B (Escape) or HOME quits. */
#include <SDL2/SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "wiiukit.h"

#define W 1280
#define H 720

static int beep_left; /* samples of beep still to play */
static double phase;

static void audio_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    Sint16 *out = (Sint16 *)stream;
    int n = len / 2;
    for (int i = 0; i < n; i++) {
        if (beep_left > 0) {
            out[i] = (Sint16)(sin(phase) * 8000);
            phase += 2.0 * M_PI * 660.0 / 48000.0;
            beep_left--;
        } else {
            out[i] = 0;
        }
    }
}

static int check_asset(void) {
    char line[64] = "";
    FILE *f = fopen(wk_data_path("hello.txt"), "r");
    if (!f) { wk_log("asset: cannot open %s", wk_data_path("hello.txt")); return 0; }
    if (!fgets(line, sizeof line, f)) line[0] = 0;
    fclose(f);
    wk_log("asset says: %s", line);
    return strncmp(line, "hello", 5) == 0;
}

static int check_save(void) {
    int runs = 0, back = -1;
    FILE *f = fopen(wk_save_path("runs.txt"), "r");
    if (f) { if (fscanf(f, "%d", &runs) != 1) runs = 0; fclose(f); }
    runs++;
    f = fopen(wk_save_path("runs.txt"), "w");
    if (!f) { wk_log("save: cannot write %s", wk_save_path("runs.txt")); return 0; }
    fprintf(f, "%d\n", runs);
    fclose(f);
    f = fopen(wk_save_path("runs.txt"), "r");
    if (f) { if (fscanf(f, "%d", &back) != 1) back = -1; fclose(f); }
    wk_log("save: run number %d", back);
    return back == runs;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    wk_init("hello");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        wk_log("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("Hello Wii U", SDL_WINDOWPOS_CENTERED,
                                       SDL_WINDOWPOS_CENTERED, W, H, 0);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    if (!win || !ren) {
        wk_log("window/renderer: %s", SDL_GetError());
        return 1;
    }
    SDL_RenderSetLogicalSize(ren, W, H);
    wk_pad_as_keyboard(NULL, 0, 1);

    SDL_AudioSpec want = {0}, have;
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 1024;
    want.callback = audio_cb;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (dev) SDL_PauseAudioDevice(dev, 0);
    else wk_log("audio: %s", SDL_GetError());

    int asset_ok = check_asset();
    int save_ok = check_save();

    float x = W / 2.0f, y = H / 2.0f;
    int left = 0, right = 0, up = 0, down = 0;
    int frames = SDL_getenv("WK_SELFTEST_FRAMES") ? SDL_atoi(SDL_getenv("WK_SELFTEST_FRAMES")) : -1;
    int running = 1;
    while (running && frames != 0) {
        if (frames > 0) frames--;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT:
                running = 0;
                break;
            case SDL_KEYDOWN:
            case SDL_KEYUP: {
                int d = e.type == SDL_KEYDOWN;
                switch (e.key.keysym.sym) {
                case SDLK_LEFT: left = d; break;
                case SDLK_RIGHT: right = d; break;
                case SDLK_UP: up = d; break;
                case SDLK_DOWN: down = d; break;
                case SDLK_RETURN:
                    if (d && !e.key.repeat) { SDL_LockAudioDevice(dev); beep_left = 48000 / 5; SDL_UnlockAudioDevice(dev); }
                    break;
                case SDLK_ESCAPE: if (d) running = 0; break;
                }
                break;
            }
            case SDL_MOUSEBUTTONDOWN:
                x = (float)e.button.x; y = (float)e.button.y;
                break;
            case SDL_MOUSEMOTION:
                if (e.motion.state) { x = (float)e.motion.x; y = (float)e.motion.y; }
                break;
            }
        }
        x += (right - left) * 8.0f;
        y += (down - up) * 8.0f;
        if (x < 40) x = 40;
        if (x > W - 40) x = W - 40;
        if (y < 40) y = 40;
        if (y > H - 40) y = H - 40;

        SDL_SetRenderDrawColor(ren, 20, 24, 48, 255);
        SDL_RenderClear(ren);
        SDL_Rect a = { 40, 40, 80, 80 }, s = { 140, 40, 80, 80 };
        SDL_SetRenderDrawColor(ren, asset_ok ? 40 : 220, asset_ok ? 200 : 40, 60, 255);
        SDL_RenderFillRect(ren, &a);
        SDL_SetRenderDrawColor(ren, save_ok ? 40 : 220, save_ok ? 200 : 40, 60, 255);
        SDL_RenderFillRect(ren, &s);
        SDL_Rect box = { (int)x - 40, (int)y - 40, 80, 80 };
        SDL_SetRenderDrawColor(ren, 250, 210, 60, 255);
        SDL_RenderFillRect(ren, &box);
        SDL_RenderPresent(ren);
    }

    if (dev) SDL_CloseAudioDevice(dev);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    wk_shutdown();
    return 0;
}
