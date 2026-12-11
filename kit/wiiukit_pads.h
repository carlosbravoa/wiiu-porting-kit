/* Redirects SDL_GameControllerGetAxis / GetButton to the kit's any-pad
 * versions (see wk_pads_any in wiiukit.h). Force-include it (-include
 * wiiukit_pads.h) into a game that reads one fixed controller. */
#ifndef WIIUKIT_PADS_H
#define WIIUKIT_PADS_H
#include "wiiukit.h"
#define SDL_GameControllerGetAxis wk_SDL_GameControllerGetAxis
#define SDL_GameControllerGetButton wk_SDL_GameControllerGetButton
#endif
