/* Force-included (-include) into a game's sources on Wii U: routes the SDL
 * OpenGL entry points to wkgl, the kit's OpenGL ES layer over GX2. */
#ifndef WKGL_SDL_H
#define WKGL_SDL_H
#include <SDL2/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif
SDL_Window *wkgl_SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags);
SDL_GLContext wkgl_SDL_GL_CreateContext(SDL_Window *window);
void wkgl_SDL_GL_DeleteContext(SDL_GLContext ctx);
int wkgl_SDL_GL_MakeCurrent(SDL_Window *window, SDL_GLContext ctx);
void wkgl_SDL_GL_SwapWindow(SDL_Window *window);
int wkgl_SDL_GL_SetSwapInterval(int interval);
int wkgl_SDL_GL_SetAttribute(SDL_GLattr attr, int value);
int wkgl_SDL_GL_GetAttribute(SDL_GLattr attr, int *value);
void wkgl_SDL_GL_GetDrawableSize(SDL_Window *window, int *w, int *h);
void wkgl_SDL_GetWindowSize(SDL_Window *window, int *w, int *h);
void *wkgl_SDL_GL_GetProcAddress(const char *name);
#ifdef __cplusplus
}
#endif

#ifndef WKGL_NO_REDIRECT
#define SDL_CreateWindow wkgl_SDL_CreateWindow
#define SDL_GL_CreateContext wkgl_SDL_GL_CreateContext
#define SDL_GL_DeleteContext wkgl_SDL_GL_DeleteContext
#define SDL_GL_MakeCurrent wkgl_SDL_GL_MakeCurrent
#define SDL_GL_SwapWindow wkgl_SDL_GL_SwapWindow
#define SDL_GL_SetSwapInterval wkgl_SDL_GL_SetSwapInterval
#define SDL_GL_SetAttribute wkgl_SDL_GL_SetAttribute
#define SDL_GL_GetAttribute wkgl_SDL_GL_GetAttribute
#define SDL_GL_GetDrawableSize wkgl_SDL_GL_GetDrawableSize
#define SDL_GetWindowSize wkgl_SDL_GetWindowSize
#define SDL_GL_GetProcAddress wkgl_SDL_GL_GetProcAddress
#endif
#endif
