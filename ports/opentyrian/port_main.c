/* Wii U entry point for OpenTyrian2000: sets up paths and input, then runs
 * the unmodified game. */
#include <stdlib.h>

#include "wiiukit.h"

int opentyrian_main(int argc, char *argv[]);

/* The game reads: arrows move, Space fires (and picks in menus), Enter
 * switches the rear weapon (and picks), left Ctrl / left Alt fire the left /
 * right sidekick, Esc is the menu, P pauses. */
static const WkKeyMap map[] = {
    { SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDLK_LEFT },
    { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDLK_RIGHT },
    { SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDLK_DOWN },
    { SDL_CONTROLLER_BUTTON_DPAD_UP, SDLK_UP },
    { SDL_CONTROLLER_BUTTON_A, SDLK_SPACE },
    { SDL_CONTROLLER_BUTTON_B, SDLK_ESCAPE },
    { SDL_CONTROLLER_BUTTON_X, SDLK_RETURN },
    { SDL_CONTROLLER_BUTTON_Y, SDLK_RETURN },
    { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDLK_LCTRL },
    { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDLK_LALT },
    { SDL_CONTROLLER_BUTTON_START, SDLK_ESCAPE },
    { SDL_CONTROLLER_BUTTON_BACK, SDLK_p },
};

int main(int argc, char *argv[]) {
    (void)argc;
    wk_init("opentyrian");
    /* Settings and saves go to <XDG_CONFIG_HOME>/opentyrian2000: the save folder. */
    setenv("XDG_CONFIG_HOME", wk_save_path(""), 1);
    wk_pad_as_keyboard(map, (int)(sizeof map / sizeof map[0]), 1);

    /* -j: the game's own joystick code stays off, the pad arrives as keys
     * through the map above; -t: the data folder. */
    char *args[] = { argv[0], "-j", "-t", (char *)wk_data_path(""), NULL };
    int rc = opentyrian_main(4, args);
    wk_shutdown();
    return rc;
}
