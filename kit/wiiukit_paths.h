/* Redirects SDL_GetBasePath / SDL_GetPrefPath to the kit's content and save
 * folders. Force-include it (-include wiiukit_paths.h) into a game that builds
 * its paths from those two calls. Works on desktop and Wii U. */
#ifndef WIIUKIT_PATHS_H
#define WIIUKIT_PATHS_H
#include "wiiukit.h"
#define SDL_GetBasePath wk_SDL_GetBasePath
#define SDL_GetPrefPath wk_SDL_GetPrefPath
#endif
