/* Force-included by wiiukit_setup into every source of a kit target: routes
 * SDL_RenderPresent through the kit so remote screenshots work in
 * SDL_Renderer games. Harmless when the remote is off. */
#ifndef WIIUKIT_HOOKS_H
#define WIIUKIT_HOOKS_H
#include "wiiukit.h"
#define SDL_RenderPresent wk_SDL_RenderPresent
#endif
