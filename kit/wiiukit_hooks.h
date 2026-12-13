/* Force-included by wiiukit_setup into every source of a kit target: routes
 * SDL_RenderPresent through the kit so remote screenshots work in
 * SDL_Renderer games. Harmless when the remote is off. */
#ifndef WIIUKIT_HOOKS_H
#define WIIUKIT_HOOKS_H
#include "wiiukit.h"
#define SDL_RenderPresent wk_SDL_RenderPresent
/* Logged on the console, to see how far a game gets when it is closed. */
#ifdef __WIIU__
#define SDL_CloseAudioDevice wk_SDL_CloseAudioDevice
#define SDL_CloseAudio wk_SDL_CloseAudio
#define SDL_Quit wk_SDL_Quit
/* Audio buffers under 1024 frames lose half the sound on the console. */
#ifndef WK_AUDIO_KEEP_SAMPLES
#define SDL_OpenAudioDevice wk_SDL_OpenAudioDevice
#define SDL_OpenAudio wk_SDL_OpenAudio
#endif
#endif
#endif
