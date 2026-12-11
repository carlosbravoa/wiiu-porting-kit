/* Wii U entry point for Quabricks: sets up paths and input, then runs the
 * unmodified game. */
#include <stdlib.h>
#include <unistd.h>

#include "wiiukit.h"

int quabricks_main(int argc, char *argv[]);

/* The game reads: arrows, Z/X rotate, C hold, Up/Space hard drop,
 * Enter pause/confirm, Esc back/quit. */
static const WkKeyMap map[] = {
    { SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDLK_LEFT },
    { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDLK_RIGHT },
    { SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDLK_DOWN },
    { SDL_CONTROLLER_BUTTON_DPAD_UP, SDLK_UP },
    { SDL_CONTROLLER_BUTTON_A, SDLK_x },
    { SDL_CONTROLLER_BUTTON_B, SDLK_z },
    { SDL_CONTROLLER_BUTTON_X, SDLK_c },
    { SDL_CONTROLLER_BUTTON_Y, SDLK_c },
    { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDLK_c },
    { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDLK_SPACE },
    { SDL_CONTROLLER_BUTTON_START, SDLK_RETURN },
    { SDL_CONTROLLER_BUTTON_BACK, SDLK_ESCAPE },
};

#ifdef QB_AUTOPLAY
/* Test aid (cmake -DQB_AUTOPLAY=ON): presses buttons by itself so the game
 * can be soak-tested in an emulator without anyone at the controls. */
static int autoplay(void *unused) {
    static const SDL_GameControllerButton seq[] = {
        SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_A,
        SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_B,
        SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
        SDL_CONTROLLER_BUTTON_DPAD_UP,
    };
    (void)unused;
    SDL_Delay(4000);
    for (unsigned i = 0;; i++) {
        SDL_Event e;
        SDL_zero(e);
        e.cbutton.button = (Uint8)seq[i % (sizeof seq / sizeof seq[0])];
        e.type = SDL_CONTROLLERBUTTONDOWN;
        SDL_PushEvent(&e);
        SDL_Delay(120);
        e.type = SDL_CONTROLLERBUTTONUP;
        SDL_PushEvent(&e);
        SDL_Delay(180);
    }
    return 0;
}
#endif

int main(int argc, char *argv[]) {
    wk_init("quabricks");
    /* Assets: the game honours QUABRICKS_DATA. Hi-scores and error.log are
     * opened by relative name, so run from the save folder. */
    setenv("QUABRICKS_DATA", wk_data_path(""), 1);
    if (chdir(wk_save_path("")) != 0) wk_log("chdir to save folder failed");
    wk_pad_as_keyboard(map, (int)(sizeof map / sizeof map[0]), 0);

#ifdef QB_AUTOPLAY
    SDL_DetachThread(SDL_CreateThread(autoplay, "autoplay", NULL));
#endif

    int rc = quabricks_main(argc, argv);
    wk_shutdown();
    return rc;
}
